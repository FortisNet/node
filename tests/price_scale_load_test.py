#!/usr/bin/env python3
"""Drive the native mobile price routes at 10k+ offered quotes/s on loopback."""
import argparse
import asyncio
import json
import os
import ssl
import tempfile
import time
from collections import Counter
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

import tls_ca

CORE = ("bitcoin", "ethereum", "binancecoin", "ripple", "solana", "algorand")
SPOT = "/v1/prices?ids=" + ",".join(CORE)
SNAPSHOT = "/v1/prices/snapshot"
DEVICES = 50000
KRAKEN_RESULT_KEYS = {
    "XBTUSD": "XXBTZUSD", "ETHUSD": "XETHZUSD", "XRPUSD": "XXRPZUSD",
    "DOGEUSD": "XDGUSD", "LTCUSD": "XLTCZUSD", "XLMUSD": "XXLMZUSD",
}


def bearer(device):
    return f"fintel_dev_{device:043d}"


async def response(reader, writer, status, body):
    writer.write(
        f"HTTP/1.1 {status}\r\nContent-Length: {len(body)}\r\n"
        "Content-Type: application/json\r\nConnection: close\r\n\r\n".encode() + body
    )
    await writer.drain()


class Upstream:
    def __init__(self):
        self.stall = False
        self.calls = Counter()
        self.stalled = asyncio.Event()

    async def handle(self, reader, writer):
        try:
            request = await reader.readuntil(b"\r\n\r\n")
            route = urlsplit(request.split(b" ", 2)[1].decode())
            query = parse_qs(route.query)
            ids = query.get("ids", [""])[0].split(",")
            cold = any(coin.startswith("load-cold-") for coin in ids) or "load-cold-" in route.path
            self.calls[route.path.split("/prices/current/")[0] or "defillama"] += 1
            if self.stall and cold:
                self.calls["stalled"] += 1
                self.stalled.set()
                await reader.read()
                return
            if route.path == "/0/public/Trades":
                pair = query["pair"][0]
                result_key = KRAKEN_RESULT_KEYS.get(pair, pair)
                trade = ["12.50", "1", time.time(), "b", "m", "", 1]
                value = {"error": [], "result": {result_key: [trade], "last": "1"}}
            elif route.path == "/api/v3/simple/price":
                value = {coin: {"usd": 100 + CORE.index(coin), "last_updated_at": int(time.time())}
                         for coin in ids if coin in CORE}
            else:
                value = {"coins": {}}
            await response(reader, writer, "200 OK", json.dumps(value).encode())
        except (OSError, EOFError):
            pass
        finally:
            writer.close()


async def get(port, path, device=0):
    reader, writer = await asyncio.open_connection("127.0.0.1", port)
    try:
        writer.write(
            f"GET {path} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n"
            f"Accept: application/json\r\nAuthorization: Bearer {bearer(device)}\r\n\r\n".encode()
        )
        await writer.drain()
        headers = (await reader.readuntil(b"\r\n\r\n")).split(b"\r\n")
        status = int(headers[0].split()[1])
        fields = dict(line.lower().split(b": ", 1) for line in headers[1:] if b": " in line)
        content = await reader.readexactly(int(fields.get(b"content-length", b"0")))
        return status, fields, json.loads(content) if content else {}
    finally:
        writer.close()


def fresh_quotes(path, body):
    quotes = body["quotes"] if path == SNAPSHOT else body["prices"].values()
    return {quote.get("id", quote.get("sourceId")) for quote in quotes
            if quote["price"] > 0 and quote["stale"] is False}


def pct(samples, percentile):
    return round(samples[min(len(samples) - 1, int(len(samples) * percentile))] * 1000, 2)


async def phase(port, upstream, seconds, rate, offset, with_cold):
    counts = Counter()
    latencies = []
    offsets = []
    pending = set()
    loop = asyncio.get_running_loop()
    start = loop.time() + 0.10
    target = int(seconds * rate)
    cold_rate = 30
    sent = sent_cold = 0

    async def call(path, device, due, cold=False):
        begun = loop.time()
        lane = "cold" if cold else "hot"
        try:
            status, headers, body = await asyncio.wait_for(get(port, path, device), 7)
            counts[f"{lane}_http_{status}"] += 1
            if cold:
                if status == 200 and len(body.get("missing", [])) == 1:
                    counts["cold_missing"] += 1
                elif status == 503 and body == {"error": "UNAVAILABLE"} and headers.get(b"retry-after") == b"1":
                    counts["cold_shed"] += 1
                else:
                    counts["bad_cold_reply"] += 1
            elif status == 200:
                fresh = fresh_quotes(path, body)
                missing = set(CORE) - fresh
                count = len(CORE) - len(missing)
                counts.update(f"not_fresh_{coin}" for coin in missing)
                counts["fresh_quotes"] += count
                if missing:
                    counts["incomplete_hot"] += 1
                    route = "snapshot" if path == SNAPSHOT else "spot"
                    counts[f"incomplete_{route}"] += 1
                if loop.time() <= start + seconds:
                    counts["fresh_quotes_in_window"] += count
        except (OSError, EOFError, ValueError, KeyError, TimeoutError):
            counts[f"{lane}_transport_or_decode_error"] += 1
        finally:
            if not cold:
                offsets.append(begun - due)
                latencies.append(loop.time() - due)

    def issue(path, device, due, cold=False):
        task = asyncio.create_task(call(path, device, due, cold))
        pending.add(task)
        task.add_done_callback(pending.discard)

    before = upstream.calls.copy()
    while sent < target or (with_cold and sent_cold < int(seconds * cold_rate)):
        now = loop.time()
        while sent < target and start + sent / rate <= now:
            issue(SNAPSHOT if sent % 2 == 0 else SPOT, (offset + sent) % DEVICES, start + sent / rate)
            sent += 1
        while with_cold and sent_cold < int(seconds * cold_rate) and start + sent_cold / cold_rate <= now:
            # A repeated cold ID fills the admitted waiter group. Distinct IDs
            # also exercise contention for provider flights.
            suffix = "shared" if sent_cold % 3 else str(sent_cold)
            issue(f"/v1/prices?ids=load-cold-{suffix}", (offset + 17 * sent_cold) % DEVICES,
                  start + sent_cold / cold_rate, cold=True)
            sent_cold += 1
        await asyncio.sleep(0.002)
    if pending:
        await asyncio.gather(*pending)
    latencies.sort()
    offsets.sort()
    result = dict(counts, offered_hot_requests=sent, offered_cold_requests=sent_cold,
                  distinct_hot_devices=min(sent, DEVICES), offered_quote_reads_per_second=sent * len(CORE) / seconds,
                  fresh_quote_reads_per_second=round(counts["fresh_quotes_in_window"] / seconds, 1),
                  hot_p50_ms=pct(latencies, .50), hot_p99_ms=pct(latencies, .99),
                  driver_scheduling_p99_ms=pct(offsets, .99), upstream_calls=dict(upstream.calls - before))
    print(json.dumps(result, sort_keys=True), flush=True)
    # A snapshot can briefly report stale at an exact freshness boundary
    # before the publisher installs the fresh backup generation.
    assert counts["hot_http_200"] == sent, result
    assert counts["incomplete_hot"] <= sent / 1000, result
    assert not counts["bad_cold_reply"] and not counts["cold_transport_or_decode_error"], result
    if with_cold:
        assert counts["cold_shed"] and (upstream.calls - before)["stalled"], result
    if rate >= 1700 and seconds >= 10:
        assert result["fresh_quote_reads_per_second"] >= 10000, result
    return offset + sent


async def run(args):
    with tempfile.TemporaryDirectory(prefix="fortis-price-scale-", dir=args.tmpdir) as root:
        root = Path(root)
        (root / "data").mkdir()
        ca, cert, key, _ = tls_ca.create_certificates(root, "DNS:localhost")
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(cert, key)
        upstream = Upstream()
        # Start both servers on loopback. The upstream mock never gets network credentials.
        async with await asyncio.start_server(upstream.handle, "127.0.0.1", 0, ssl=tls) as mock:
            try:
                node_port = args.port
                env = dict(os.environ, FORTIS_ENABLE_TEST_PRICE_ROUTE="1",
                           FORTIS_TEST_PRICE_UPSTREAM_PORT=str(mock.sockets[0].getsockname()[1]),
                           FORTIS_TEST_PRICE_UPSTREAM_CA=str(ca), FORTIS_CA_BUNDLE_PATH=str(ca),
                           FORTIS_NATIVE_PRICE_ROUTE_CANARY="1", FORTIS_PRICE_SNAPSHOT_ENABLED="1",
                           FORTIS_SPLIT_PRICE_STORE="1", FORTIS_TEST_PRICE_LOAD_DEVICES=str(DEVICES),
                           FORTIS_KV_DIR=str(root / "data"), FORTIS_HTTP_MAX_WORKERS=str(args.workers))
                with (root / "node.log").open("wb") as log:
                    node = await asyncio.create_subprocess_exec(args.binary, str(node_port), env=env,
                                                                stdout=log, stderr=log)
                    try:
                        deadline = time.monotonic() + 240
                        while time.monotonic() < deadline and node.returncode is None:
                            try:
                                status, _, body = await asyncio.wait_for(get(node_port, SNAPSHOT), 1)
                                if status == 200 and fresh_quotes(SNAPSHOT, body) == set(CORE):
                                    break
                            except (OSError, EOFError, TimeoutError):
                                pass
                            await asyncio.sleep(.25)
                        else:
                            raise RuntimeError("native routes did not warm")
                        offset = await phase(node_port, upstream, args.seconds, args.rate, 0, False)
                        upstream.stall = True
                        await phase(node_port, upstream, args.seconds, args.rate, offset, True)
                    except BaseException:
                        print((root / "node.log").read_text(errors="replace")[-8000:], flush=True)
                        raise
                    finally:
                        if node.returncode is None:
                            node.terminate()
                        await node.wait()
            finally:
                mock.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary")
    parser.add_argument("--port", type=int, required=True, help="unused local node port")
    parser.add_argument("--seconds", type=float, default=36, help="duration per phase")
    parser.add_argument("--rate", type=int, default=1700, help="hot HTTP requests per second")
    parser.add_argument("--workers", type=int, default=16)
    parser.add_argument("--tmpdir", help="directory for isolated node storage and test CA")
    asyncio.run(run(parser.parse_args()))
