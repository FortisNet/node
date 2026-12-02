#!/usr/bin/env python3
"""Native HTTP integration against isolated HTTPS RPC fixtures."""
import json
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import address_routes_test as routes
from discovery_route_harness import set_clock

FIXTURE = json.loads((Path(__file__).parent / "corpus/ethereum_balance_evidence_mainnet.json").read_text())
BLOCK = FIXTURE["checkpoint"]
TIMESTAMP = BLOCK["timestampMs"]
NOW = TIMESTAMP + 60_000
ADDRESS = FIXTURE["address"]
ABSENT = FIXTURE["absentAddress"]
GENESIS = "0xd4e56740f876aef8c010b86a40d5f56745a118d0906a34e69aec8c0db1cb8fa3"
# The address harness seeds B against wall time, so historical RPC clocks
# do not expire the credential before the request reaches the handler.
AUTH = "fintel_dev_" + "B" * 43
SECRET = "private-rpc-fixture-key"
PRIMARY = "primary.example"
FALLBACK = "fallback.example"


class Rpc:
    def __init__(self, large_block=False):
        self.large_block = large_block
        self.lock = threading.Lock()
        self.mode = {}

    def host_for(self, _method, _path, _body):
        return "api.coingecko.com"

    def answer(self, method, host, _path, body):
        if method != "POST":
            return 503, b"", 0, False
        req = json.loads(body)
        operation, args = req["method"], req["params"]
        mode = self.mode.get(host, "normal")
        result = None
        delay = 0
        if mode == "down":
            return 503, b"", 0, False
        if operation == "eth_chainId":
            result = "0x5" if mode == "wrong_chain" else "0x1"
            delay = 3000 if mode == "timeout" else 0
        elif operation == "eth_getBlockByNumber":
            if args[0] == "0x0":
                result = {"number": "0x0", "hash": GENESIS if mode != "wrong_genesis" else BLOCK["hash"]}
            else:
                assert args == ["latest", False] or args == [BLOCK["height"], False], args
                result = {
                    "number": BLOCK["height"],
                    "hash": GENESIS if mode == "wrong_header" else BLOCK["hash"],
                    "stateRoot": BLOCK["stateRoot"],
                    "timestamp": hex(TIMESTAMP // 1000),
                }
                if self.large_block:
                    result["transactions"] = ["0x" + "a" * 64] * 625
        elif operation == "eth_getBalance":
            if mode == "fail_mid_read":
                return 503, b"", 0, False
            assert args == [args[0], {"blockHash": BLOCK["hash"], "requireCanonical": True}], args
            result = "0x2a" if host == FALLBACK else "0x44"
        elif operation == "eth_getProof":
            assert args == [args[0], [], BLOCK["height"]], args
            result = {"balance": "0x9999"}  # Deliberately differs from the proven balance.
            if mode != "missing_proof":
                proof = FIXTURE["absenceProof"] if args[0] == ABSENT else FIXTURE["accountProof"]
                if mode == "wrong_address":
                    proof = FIXTURE["absenceProof"]
                elif mode == "tampered":
                    proof = list(proof)
                    proof[-1] = proof[-1][:-1] + ("0" if proof[-1][-1] != "0" else "1")
                elif mode == "truncated":
                    proof = proof[:-1]
                result["accountProof"] = proof
        else:
            return 503, b"", 0, False  # Incidental price enrichment is outside this fixture.
        return 200, json.dumps({"jsonrpc": "2.0", "id": 1, "result": result}).encode(), delay, True


def write_private(path, text):
    path.touch(mode=0o600)
    path.write_text(text)


def check(binary, parent, name, primary="normal", secondary="normal", now=NOW, with_anchor=True):
    root = parent / name
    root.mkdir()
    rpc = Rpc(large_block=name == "reported")
    rpc.mode = {PRIMARY: primary, FALLBACK: secondary}
    upstream = routes.Upstream(root, rpc)
    clock = root / "clock"
    set_clock(clock, now)
    profile = root / "profile"
    write_private(profile, f"first group-a proof https://{PRIMARY}/{SECRET}\n"
                           f"second group-b proof https://{FALLBACK}/{SECRET}\n")
    env = {"FORTIS_ETHEREUM_RPC_PROFILE_FILE": str(profile), "FORTIS_TEST_ADDRESS_MANUAL_JOBS": "1"}
    if with_anchor:
        checkpoint = root / "checkpoint"
        write_private(checkpoint, f"1 {BLOCK['height']} {BLOCK['hash']} {BLOCK['stateRoot']} {TIMESTAMP}\n")
        env["FORTIS_ETHEREUM_CHECKPOINT_FILE"] = str(checkpoint)
    kv = root / "kv"
    kv.mkdir()
    server = None
    try:
        server = routes.Server(binary, kv, clock, upstream, env)
        base = "/api/v1/wallet/networks/eth-mainnet/addresses"

        def request(address=ADDRESS, suffix="balance-evidence", auth=True):
            headers = {"Authorization": f"Bearer {AUTH}"} if auth else {}
            status, headers, body = server.request("GET", f"{base}/{address}/{suffix}", headers=headers)
            assert SECRET.encode() not in body and AUTH.encode() not in body
            assert headers.get("cache-control") == "no-store", headers
            return status, json.loads(body)

        if name == "reported":
            assert request(auth=False)[0] == 401
            assert request(suffix="balance-evidence?mode=proof&mode=reported")[0] == 400
            with ThreadPoolExecutor(max_workers=1) as executor:
                pending = executor.submit(request)
                end = time.monotonic() + 3
                while not upstream.calls() and time.monotonic() < end:
                    time.sleep(0.01)
                assert upstream.calls()
                begin = time.monotonic()
                assert server.request("GET", "/healthz", timeout=2)[0] == 200
                assert time.monotonic() - begin < 2
                status, result = pending.result()
            assert status == 200 and result["verification"] == "provider-reported", result
            assert result["source"] == "second" and result["operatorGroup"] == "group-b", result
            assert result["observedAtMs"] == NOW and result["cache"] == "uncached"
            assert result["balanceRaw"] == "42" and result["block"]["hash"] == BLOCK["hash"]
        elif name == "cached":
            status, result = request(suffix="balances")
            assert status == 200 and result["native"]["balanceRaw"] == "42", result
            assert result["native"]["source"] == "second", result
            original = result["asOf"]
            before = len(upstream.calls())
            set_clock(clock, NOW + 5000)
            status, result = request(suffix="balances")
            assert status == 200 and result["cache"]["hit"] is True, result
            assert result["native"]["source"] == "second" and result["asOf"] == original, result
            assert len(upstream.calls()) == before
            calls = [(entry[1], json.loads(entry[3])["method"]) for entry in upstream.calls()
                     if entry[0] == "POST" and entry[1] in (PRIMARY, FALLBACK)]
            for host in (PRIMARY, FALLBACK):
                assert [op for used, op in calls if used == host] == [
                    "eth_chainId", "eth_getBlockByNumber", "eth_getBlockByNumber", "eth_getBalance"
                ], calls
        elif name in ("present", "absent", "wrong_chain", "wrong_genesis"):
            present = name != "absent"
            status, result = request(ADDRESS if present else ABSENT, "balance-evidence?mode=proof")
            assert status == 200 and result["verification"] == "proof-verified", result
            assert result["accountExists"] is present, result
            assert result["balanceRaw"] == (FIXTURE["balanceRaw"] if present else "0"), result
            assert result["accountProof"] == (FIXTURE["accountProof"] if present else FIXTURE["absenceProof"])
            assert result["block"]["finality"] == "finalized"
            assert result["source"] == ("second" if name.startswith("wrong_") else "first"), result
            if name.startswith("wrong_"):
                assert all(ADDRESS not in call[3] for call in upstream.calls() if call[1] == PRIMARY)
        else:
            suffix = "balance-evidence" if name in ("all_down", "reported_stale") else "balance-evidence?mode=proof"
            status, result = request(suffix=suffix)
            expected = {
                "all_down": "provider_unavailable",
                "reported_stale": "stale_block",
                "unconfigured": "checkpoint_unconfigured",
                "stale": "checkpoint_stale",
                "future": "checkpoint_stale",
                "missing_proof": "proof_unavailable",
            }.get(name, "verification_failed")
            assert (status, result) == (503, {"status": "unavailable", "reason": expected}), result
            if name in ("stale", "future", "unconfigured"):
                assert not upstream.calls()
        assert all("authorization" not in headers for headers in upstream.call_headers())
    finally:
        if server:
            server.stop()
            output = server.process.stdout.read() + server.process.stderr.read()
            assert SECRET.encode() not in output and AUTH.encode() not in output and ADDRESS.encode() not in output
        upstream.close()


def main():
    binary = sys.argv[1]
    with tempfile.TemporaryDirectory(prefix="eth-balance-evidence-") as temp:
        root = Path(temp)
        cases = [
            ("reported", {"primary": "timeout"}),
            ("cached", {"primary": "fail_mid_read"}),
            ("all_down", {"primary": "down", "secondary": "down"}),
            ("reported_stale", {"now": TIMESTAMP + 6 * 60_000}),
            ("wrong_chain", {"primary": "wrong_chain"}),
            ("wrong_genesis", {"primary": "wrong_genesis"}),
            ("present", {}),
            ("absent", {}),
            ("stale", {"now": TIMESTAMP + 61 * 60_000}),
            ("future", {"now": TIMESTAMP - 1000}),
            ("unconfigured", {"with_anchor": False}),
            *((mode, {"primary": mode, "secondary": mode})
              for mode in ("tampered", "truncated", "wrong_header", "wrong_address", "missing_proof")),
        ]
        for name, options in cases:
            check(binary, root, name, **options)
        print(f"Ethereum balance evidence: {len(cases)} native integration cases passed")


if __name__ == "__main__":
    main()
