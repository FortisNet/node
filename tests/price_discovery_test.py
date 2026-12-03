#!/usr/bin/env python3
"""Exercise spot discovery admission and operator disable over the mobile route."""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.parse import parse_qs, quote, urlsplit

from price_spot_mixed_integration_route_test import CONTRACT, TOKEN, Upstream, port, request


HEADERS = {"Authorization": "Bearer " + TOKEN, "Accept": "application/json"}


def spot(port_number, ids, fiat="usd"):
    code, headers, body = request(
        port_number, "/v1/prices?ids=" + quote(",".join(ids), safe="") + "&fiat=" + fiat, HEADERS)
    assert code == 200, (code, body)
    assert headers["x-rate-limit-cost"] == "1", headers
    return json.loads(body)


def start(binary, port_number, environment):
    process = subprocess.Popen([binary, str(port_number)], env=environment,
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    try:
        for _ in range(200):
            assert process.poll() is None, process.stderr.read().decode()
            try:
                with socket.create_connection(("127.0.0.1", port_number), timeout=.1):
                    return process
            except OSError:
                time.sleep(.025)
        raise AssertionError("node did not start")
    except BaseException:
        stop(process)
        raise


def stop(process):
    if process is not None:
        if process.poll() is None:
            process.terminate()
        process.communicate(timeout=10)


def run(fixture, operator):
    with tempfile.TemporaryDirectory(prefix="fortis-discovery-") as target:
        root = Path(target)
        upstream = Upstream(root)
        directory = root / "kv"
        directory.mkdir()
        app_port = port()
        env = dict(os.environ, FORTIS_KV_DIR=str(directory), FORTIS_ENABLE_TEST_PRICE_ROUTE="1",
                   FORTIS_NATIVE_PRICE_ROUTE_CANARY="1", FORTIS_SPLIT_PRICE_STORE="1",
                   FORTIS_TEST_PRICE_LOAD_DEVICES="1", FORTIS_CA_BUNDLE_PATH=str(upstream.ca),
                   FORTIS_TEST_PRICE_UPSTREAM_PORT=str(upstream.port),
                   FORTIS_TEST_PRICE_UPSTREAM_CA=str(upstream.ca))
        process = None
        token = "eip155:1:erc20:" + CONTRACT
        alias = "eth-mainnet:erc20:" + CONTRACT
        wrong = "eip155:1:erc20:0x3333333333333333333333333333333333333333"
        try:
            process = start(fixture, app_port, env)
            identity = spot(app_port, [token])
            assert identity["prices"][token]["price"] == 123.45, identity
            mismatch = spot(app_port, [wrong], "eur")
            assert mismatch["missing"] == [wrong] and not mismatch["prices"], mismatch

            # Unknown requests from this device can consume at most 128 new
            # identities per minute, including the two contract lookups above.
            # EUR keeps the fixture on the primary lane for this unique-ID burst.
            for start_index in (0, 100):
                unknown = [f"disc{i:03}" for i in range(start_index, start_index + 100)]
                result = spot(app_port, unknown, "eur")
                assert result["missing"] == unknown and not result["prices"], result
            with upstream.lock:
                asked = {coin for path, _ in upstream.observed for coin in
                         parse_qs(urlsplit(path).query).get("ids", [""])[0].split(",")
                         if coin.startswith("disc")}
            assert len(asked) == 126, asked
            cached = spot(app_port, [token])
            assert cached["prices"][token]["cache"]["hit"], cached

            command = [operator, "token", "disable", alias]
            live = subprocess.run(command, env=env, capture_output=True, check=False)
            assert live.returncode == 1 and b"exclusively open" in live.stderr, live
            stop(process)
            process = None
            subprocess.run(command, env=env, capture_output=True, check=True)
            process = start(fixture, app_port, env)
            with upstream.lock:
                before = len(upstream.observed)
            result = spot(app_port, [token, alias])
            assert not result["prices"] and result["missing"] == [token, alias], result
            with upstream.lock:
                assert len(upstream.observed) == before, upstream.observed[before:]
            print("126 unknown IDs reached upstream after two contract lookups. "
                  "The CLI refused live storage and disabled both contract aliases across restart.")
        finally:
            stop(process)
            upstream.close()


if __name__ == "__main__":
    run(*sys.argv[1:])
