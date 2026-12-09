#!/usr/bin/env python3
"""Native additions to POST /v1/sync that the TypeScript replay cannot
express, because the earlier server had neither:

  1. `balances`: a `balance` journal event is written only to a request that
     asks for balances, JSON and protobuf, in journal order with the
     transfers around it. A request that does not ask sees transfers only and
     the earlier `supportedModels`.
  2. `pollHint`: a request that asks is told `nextPollAfterMs` (5 s after a
     page with a pending transfer, 15 s after any other change, 2 min after
     an empty page, nothing extra when it did not ask).
  3. The opt-in flags must be booleans (400 otherwise).
  4. The change detector publishes the balance it saw move: replaying the
     recorded change-detection passes of address_core.json (1.5 ETH, then
     1.2 ETH) leaves one `balance` event for the account, carrying the new
     native balance and the block it was read at. The first pass only
     records what it saw and publishes nothing.

Usage: sync_balance_test.py <address test binary>

Also run by sync_route_native_test.py, which `make test` calls.
"""
import json
import sys
import tempfile
from pathlib import Path

import address_routes_test as replay
import discovery_route_harness as harness
import sync_route_native_test as native

NOW = native.NOW
NET = native.NET
ADDRESS = "0x" + "d" * 40
BALANCE_FIELDS = {"blockNumber": 23900025, "native": "1200000000000000000",
                  "tokens": {"0x" + "c" * 40: "5000000"}}


def varint_bytes(value):
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)


def proto_request(cursor, balances, poll_hint):
    body = b"\x0a" + varint_bytes(len(cursor)) + cursor.encode()
    if balances:
        body += varint_bytes(16 << 3) + b"\x01"
    if poll_hint:
        body += varint_bytes(17 << 3) + b"\x01"
    return body


def wire_fields(data):
    """(field, value) pairs: varints as ints, 64-bit as doubles, bytes as bytes."""
    import struct
    position, out = 0, []
    while position < len(data):
        tag, position = native.varint(data, position)
        field, wire = tag >> 3, tag & 7
        if wire == 0:
            value, position = native.varint(data, position)
        elif wire == 1:
            value = struct.unpack("<d", data[position:position + 8])[0]
            position += 8
        elif wire == 2:
            size, position = native.varint(data, position)
            value = data[position:position + size]
            position += size
        else:
            raise ValueError(f"wire type {wire}")
        out.append((field, value))
    return out


def struct_value(payload):
    """A google.protobuf.Value: number, string or nested Struct."""
    fields = dict(wire_fields(payload))
    if 2 in fields:
        return fields[2]
    if 3 in fields:
        return fields[3].decode()
    if 5 in fields:
        return struct_fields(fields[5])
    return None


def struct_fields(payload):
    """A google.protobuf.Struct as a dict."""
    out = {}
    for _, entry in wire_fields(payload):
        pair = dict(wire_fields(entry))
        out[pair[1].decode()] = struct_value(pair.get(2, b""))
    return out


def sync(server, token, body, protobuf=False, content="application/json"):
    headers = {"Authorization": "Bearer " + token, "Content-Type": content,
               "Accept": "application/protobuf" if protobuf else "application/json"}
    return server.request("POST", "/v1/sync", body=body, headers=headers, timeout=60)


def append(server, events):
    status, _, body = server.request(
        "POST", "/probe/test-sync-append",
        body=json.dumps({"network": NET, "address": ADDRESS, "events": events, "rollback": False}).encode(),
        headers={"Content-Type": "application/json"}, timeout=60)
    if status != 200:
        raise RuntimeError(f"append {status} {body[:200]!r}")


def transfer(index, status):
    record = f"{NET}:0x{index:064x}"
    return {"entityKey": {"id": record}, "operation": "upsert",
            "fields": dict(native.FIELDS, id=record, status=status), "changedAt": NOW}


def check_route(binary, root, upstream, failures):
    kv = Path(root) / "kv-route"
    kv.mkdir()
    clock = Path(root) / "clock-route"
    harness.set_clock(clock, NOW)
    server = replay.Server(binary, kv, clock, upstream, {})
    client = native.Client(server)

    def fail(message):
        failures.append("route: " + message)

    try:
        # The account exists once something was journaled for it.
        append(server, [transfer(1, "confirmed")])
        client.watch(native.TOKEN_A, ADDRESS)
        zero = f"s2_{NOW:013d}_{'0' * 20}"

        status, _, payload = sync(server, native.TOKEN_A, json.dumps({"cursor": zero, "pollHint": True}).encode())
        page = json.loads(payload)
        if status != 200 or page.get("nextPollAfterMs") != 15000 or len(page["changes"]) != 1:
            fail(f"page with a confirmed transfer: {status} {payload[:200]!r}")
        head = page["cursor"]

        # An empty page: the idle interval, and only when asked for.
        status, _, payload = sync(server, native.TOKEN_A, json.dumps({"cursor": head, "pollHint": True}).encode())
        page = json.loads(payload)
        if status != 200 or page.get("nextPollAfterMs") != 120000 or page["changes"]:
            fail(f"empty page with hint: {status} {payload[:200]!r}")
        status, _, payload = sync(server, native.TOKEN_A, json.dumps({"cursor": head}).encode())
        if status != 200 or "nextPollAfterMs" in json.loads(payload):
            fail(f"empty page without hint: {status} {payload[:200]!r}")

        append(server, [{"model": "balance", "entityKey": {}, "operation": "upsert", "fields": BALANCE_FIELDS,
                         "changedAt": NOW}])
        append(server, [transfer(2, "pending")])

        # Without the flag: exactly the earlier answer shape, transfers only.
        status, _, payload = sync(server, native.TOKEN_A, json.dumps({"cursor": zero}).encode())
        page = json.loads(payload)
        if (status != 200 or [c["model"] for c in page["changes"]] != ["transfer", "transfer"]
                or page["supportedModels"] != ["transfer"] or "nextPollAfterMs" in page):
            fail(f"plain request: {payload[:300]!r}")

        # With both flags, JSON.
        status, _, payload = sync(server, native.TOKEN_A,
                                  json.dumps({"cursor": zero, "balances": True, "pollHint": True}).encode())
        page = json.loads(payload)
        models = [c["model"] for c in page["changes"]]
        if status != 200 or models != ["transfer", "balance", "transfer"]:
            fail(f"balances request models {models} ({status})")
        else:
            balance = page["changes"][1]
            if balance["key"] != {"network": NET, "address": ADDRESS}:
                fail(f"balance key {balance['key']}")
            if balance["fields"] != BALANCE_FIELDS or balance["operation"] != "upsert":
                fail(f"balance fields {balance['fields']}")
            versions = [c["version"] for c in page["changes"]]
            if versions != sorted(versions):
                fail(f"balance out of journal order {versions}")
        if page.get("supportedModels") != ["transfer", "balance"]:
            fail(f"supportedModels {page.get('supportedModels')}")
        if page.get("nextPollAfterMs") != 5000:
            fail(f"pending page hint {page.get('nextPollAfterMs')}")

        # With both flags, protobuf both ways.
        status, _, payload = sync(server, native.TOKEN_A, proto_request(zero, True, True), protobuf=True,
                                  content="application/protobuf")
        models, supported, next_poll, balance_fields = [], [], None, None
        for field, value in wire_fields(payload) if status == 200 else []:
            if field == 6:
                supported.append(value.decode())
            elif field == 7:
                change = dict(wire_fields(value))
                models.append(change[1].decode())
                if change[1] == b"balance":
                    balance_fields = struct_fields(change[6])
            elif field == 8:
                next_poll = value
        if status != 200 or models != ["transfer", "balance", "transfer"]:
            fail(f"protobuf models {models} ({status})")
        if supported != ["transfer", "balance"] or next_poll != 5000:
            fail(f"protobuf supported {supported} next {next_poll}")
        if balance_fields != BALANCE_FIELDS:
            fail(f"protobuf balance fields {balance_fields}")
        # A protobuf request without the flags sees neither addition.
        status, _, payload = sync(server, native.TOKEN_A, proto_request(zero, False, False), protobuf=True,
                                  content="application/protobuf")
        plain = [dict(wire_fields(value))[1] for field, value in wire_fields(payload) if field == 7]
        if plain != [b"transfer", b"transfer"] or any(field == 8 for field, _ in wire_fields(payload)):
            fail(f"plain protobuf request {plain}")

        for flag in ("balances", "pollHint"):
            for bad in ("true", 1, None, []):
                status, _, payload = sync(server, native.TOKEN_A, json.dumps({"cursor": zero, flag: bad}).encode())
                if status != 400:
                    fail(f"{flag}={bad!r} answered {status}")
        if server.process.poll() is not None:
            fail("server exited")
    finally:
        server.stop()


def check_detector(binary, root, failures):
    fixture = replay.load_fixture("address_core.json")
    cases = [case for case in fixture["cases"] if case["group"] == "jobs"]
    names = [case["name"] for case in cases]
    wanted = cases[:names.index("changeMoved") + 1]
    table = replay.Table(fixture["providers"], fixture["cases"])
    upstream = replay.Upstream(root + "/detector-upstream", table)
    kv = Path(root) / "kv-detector"
    kv.mkdir()
    clock = Path(root) / "clock-detector"
    harness.set_clock(clock, wanted[0]["at"])
    server = replay.Server(binary, kv, clock, upstream, fixture.get("env") or {})
    lanes = replay.Lanes()

    def fail(message):
        failures.append("detector: " + message)

    def balances(at):
        zero = f"s2_{at:013d}_{'0' * 20}"
        status, _, payload = sync(server, fixture["token"], json.dumps({"cursor": zero, "balances": True}).encode())
        if status != 200:
            fail(f"sync {status} {payload[:200]!r}")
            return []
        return [change for change in json.loads(payload)["changes"] if change["model"] == "balance"]

    try:
        replay_failures = []
        for case in wanted:
            replay.run_case(server, upstream, table, clock, fixture["token"], case, replay_failures, lanes)
            if case["name"] == "changeBaseline" and balances(case["at"]):
                fail("the first reading published a balance")
        failures.extend("detector replay: " + failure for failure in replay_failures)
        published = balances(wanted[-1]["at"])
        if len(published) != 1:
            fail(f"{len(published)} balance events after the balance moved")
        else:
            change = published[0]
            expected = {"blockNumber": 0x16caf79, "native": "1200000000000000000", "tokens": {}}
            if change["fields"] != expected:
                fail(f"published {change['fields']} != {expected}")
            if change["key"] != {"network": "eth-mainnet", "address": "0x" + "2" * 40}:
                fail(f"published key {change['key']}")
    finally:
        server.stop()
        upstream.close()


def run(binary, root, failures):
    """Both checks, each with its own upstream and store under `root`."""
    route_root = Path(root) / "balance-route"
    route_root.mkdir()
    upstream = replay.Upstream(str(route_root), replay.Table({}, []))
    try:
        check_route(binary, str(route_root), upstream, failures)
    finally:
        upstream.close()
    detector_root = Path(root) / "balance-detector"
    (detector_root / "detector-upstream").mkdir(parents=True)
    check_detector(binary, str(detector_root), failures)


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    binary = sys.argv[1]
    failures = []
    with tempfile.TemporaryDirectory(prefix="fortis-sync-balance-") as root:
        run(binary, root, failures)
    if failures:
        print(f"sync balance checks: {len(failures)} failure(s)")
        for failure in failures:
            print(" -", failure)
        raise SystemExit(1)
    print("sync balance checks passed")


if __name__ == "__main__":
    main()
