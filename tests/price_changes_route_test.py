#!/usr/bin/env python3
"""GET /v1/prices/changes: price changes calculated from stored candles.

A native route with no TypeScript counterpart, so there is no recorded corpus
to replay. The test binary seeds candles that end at the current hour
(FORTIS_TEST_HISTORY_CHANGES_SEED=1, tests/server/test_probes_market.cpp):

  rising-coin  +1% an hour for eight days, +2% a day for forty days;
  gap-coin     the same hours without the candle an hour before the newest;
  stale-coin   hours that stopped five hours ago.

Checks: every window of a complete series; a missing baseline gives null for
that window only; a stale series gives null throughout; an unknown coin is
all null and an unrecognized id is listed as invalid; the id limit, the fiat
rule and the device policy; and no provider request is ever made.

Usage: price_changes_route_test.py <history test binary>
Also run by price_history_route_test.py, which `make test` calls.
"""
import json
import socket
import sys
import tempfile
from pathlib import Path

import price_history_route_test as history
import tls_ca

WINDOWS = ("change1hPct", "change6hPct", "change24hPct", "change7dPct", "change30dPct")


def close(value, expected):
    return value is not None and abs(value - expected) < 1e-6 * max(1.0, abs(expected))


def run(binary, root, failures):
    def fail(message):
        failures.append("price changes: " + message)

    # The route makes no provider request. The test binary still needs an
    # upstream to be configured, so give it a listener that counts connections.
    ca, _, _, _ = tls_ca.create_certificates(Path(root), "DNS:localhost")
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(16)
    listener.setblocking(False)
    process, port = history.start(binary, Path(root) / "changes", history_env={
        "FORTIS_TEST_HISTORY_CHANGES_SEED": "1",
        "FORTIS_TEST_HISTORY_UPSTREAM_PORT": str(listener.getsockname()[1]),
        "FORTIS_TEST_HISTORY_UPSTREAM_CA": str(ca),
    })
    try:
        url = "/v1/prices/changes?ids=rising-coin,gap-coin,stale-coin,never-seen-coin,rising-coin,bad%20id"
        status, headers, body = history.request(port, "GET", url)
        if status != 200:
            fail(f"status {status} {body[:200]!r}")
            return
        if headers.get("cache-control") != "private, no-store" or "application/json" not in headers.get(
                "content-type", ""):
            fail(f"headers {headers}")
        page = json.loads(body)
        changes = page["changes"]
        if page["fiat"] != "usd" or page["invalid"] != ["bad id"]:
            fail(f"envelope {page['fiat']!r} invalid {page['invalid']}")
        if sorted(changes) != ["gap-coin", "never-seen-coin", "rising-coin", "stale-coin"]:
            fail(f"ids {sorted(changes)}")

        rising = changes.get("rising-coin", {})
        expected = {"change1hPct": 1.01 ** 1, "change6hPct": 1.01 ** 6, "change24hPct": 1.01 ** 24,
                    "change7dPct": 1.01 ** 168, "change30dPct": 1.02 ** 30}
        for name, growth in expected.items():
            if not close(rising.get(name), (growth - 1) * 100):
                fail(f"rising-coin {name} {rising.get(name)} != {(growth - 1) * 100}")
        if rising.get("sourceId") != "rising-coin" or not rising.get("hourlyAsOf") or not rising.get("dailyAsOf"):
            fail(f"rising-coin identity {rising}")

        # The candle an hour back is missing: 1h cannot be stated; the wider
        # windows have their own baselines and still can.
        gap = changes.get("gap-coin", {})
        if gap.get("change1hPct") is not None:
            fail(f"gap-coin 1h {gap.get('change1hPct')} stated across a gap")
        if not close(gap.get("change6hPct"), (1.01 ** 6 - 1) * 100) or not close(
                gap.get("change24hPct"), (1.01 ** 24 - 1) * 100):
            fail(f"gap-coin wider windows {gap}")
        if gap.get("change30dPct") is not None or gap.get("dailyAsOf") is not None:
            fail(f"gap-coin has no daily series but answered {gap}")

        for name in ("stale-coin", "never-seen-coin"):
            row = changes.get(name, {})
            if any(row.get(window) is not None for window in WINDOWS) or row.get("hourlyAsOf") is not None:
                fail(f"{name} stated a figure: {row}")

        # Limits and refusals.
        many = ",".join(f"coin-{index}" for index in range(51))
        cases = [
            (f"/v1/prices/changes?ids={many}", 400),
            ("/v1/prices/changes?ids=rising-coin&fiat=eur", 400),
            ("/v1/prices/changes", 400),
            ("/v1/prices/changes?ids=", 400),
        ]
        for target, want in cases:
            status, _, body = history.request(port, "GET", target)
            if status != want:
                fail(f"{target[:60]} answered {status}, want {want} ({body[:120]!r})")
        fifty = ",".join(f"coin-{index}" for index in range(50))
        status, _, body = history.request(port, "GET", f"/v1/prices/changes?ids={fifty}")
        if status != 200 or len(json.loads(body)["changes"]) != 50:
            fail(f"fifty ids answered {status}")
        status, _, _ = history.request(port, "GET", "/v1/prices/changes?ids=rising-coin", auth=False)
        if status != 401:
            fail(f"unauthenticated answered {status}")
        status, _, _ = history.request(port, "GET", "/v1/prices/changes?ids=rising-coin", origin="https://example.com")
        if status != 403:
            fail(f"browser origin answered {status}")
        status, _, body = history.request(port, "HEAD", "/v1/prices/changes?ids=rising-coin")
        if status != 200 or body:
            fail(f"HEAD answered {status} with {len(body)} bytes")
        try:
            listener.accept()
            fail("the route contacted a provider")
        except BlockingIOError:
            pass
        if process.poll() is not None:
            fail("server exited")
    finally:
        history.stop(process)
        listener.close()


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    failures = []
    with tempfile.TemporaryDirectory(prefix="price-changes-") as root:
        run(sys.argv[1], root, failures)
    if failures:
        print(f"price changes checks: {len(failures)} failure(s)")
        for failure in failures:
            print(" -", failure)
        raise SystemExit(1)
    print("price changes checks passed")


if __name__ == "__main__":
    main()
