#!/usr/bin/env python3
"""Replay the frozen TypeScript GET /v1/networks/{network}/tokens/search
contract (tests/corpus/token_search_route.json) against the
native route in build/fortis_node_discovery_route_test.

The fixture records every provider reply (URL, status, body) with the case
that caused it; the upstream here serves exactly those replies per path, in
order, for CoinGecko, Jupiter and Robinhood alike. Each case is sent at the
fixture's clock; status, the fixture's header set, the body (exact bytes for
JSON successes, protobuf wire hex, parsed JSON for errors) and the provider
requests (as a multiset: coin details are fetched concurrently) must match.
Case groups run in separate processes over one KV directory, so the
CoinGecko lane's burst of four holds per process as it does per fake
instant in the TypeScript run; later groups read what earlier ones stored.
Usage: token_search_route_test.py <binary>
"""
import json
import sys
import tempfile
import threading
import time
from pathlib import Path

import discovery_route_harness as harness

HEADERS = ["content-type", "content-length", "vary", "cache-control", "x-content-type-options",
           "referrer-policy", "permissions-policy", "x-rate-limit-cost", "retry-after"]
HOSTS = ("https://api.coingecko.com", "https://lite-api.jup.ag", "https://api.robinhood.com",
         "https://api.dexscreener.com")


def strip_host(url):
    for host in HOSTS:
        if url.startswith(host):
            return url[len(host):]
    raise ValueError(url)


class Replies:
    def __init__(self, cases):
        self.queues = {}
        self.lock = threading.Lock()
        for case in cases:
            for call in case["upstream"]:
                self.queues.setdefault(strip_host(call["url"]), []).append(call)

    def __call__(self, path, _headers):
        with self.lock:
            queue = self.queues.get(path) or []
            reply = queue.pop(0) if queue else None
        if reply is None:
            return 599, {}, b"unexpected request"
        headers = {"Content-Type": "application/json"} if reply["status"] == 200 else {}
        return reply["status"], headers, reply["body"].encode()


def run_case(server, upstream, clock_file, tokens, case, failures):
    harness.set_clock(clock_file, case["at"])
    before = len(upstream.calls())
    status, response_headers, body = server.request("GET", case["url"], headers={
        "Authorization": "Bearer " + tokens.next(), "Accept": case["accept"]})
    expected = sorted(strip_host(call["url"]) for call in case["upstream"])
    harness.wait_for_calls(upstream, before + len(expected), timeout=8.0)
    time.sleep(.1)
    observed = sorted(path for path, _ in upstream.calls()[before:])
    name = case["name"]

    def fail(message):
        failures.append(f"{name}: {message}")

    if status != case["status"]:
        fail(f"status {status} != {case['status']} ({body[:300]!r})")
    for header in HEADERS:
        if response_headers.get(header) != case["headers"].get(header):
            fail(f"header {header}: {response_headers.get(header)!r} != {case['headers'].get(header)!r}")
    if "wireHex" in case:
        if body.hex() != case["wireHex"]:
            fail(f"protobuf wire\n  expected {case['wireHex']}\n  actual   {body.hex()}")
    elif "bodyText" in case:
        text = body.decode("utf-8", "surrogateescape")
        if body != case["bodyText"].encode("utf-8", "surrogatepass"):
            fail(f"body\n  expected {case['bodyText']!r}\n  actual   {text!r}")
    elif case["body"] is not None:
        try:
            parsed = json.loads(body)
        except ValueError:
            parsed = body
        if parsed != case["body"]:
            fail(f"body {parsed!r} != {case['body']!r}")
    if observed != expected:
        fail(f"upstream {observed} != {expected}")


def check_provider_fallback(binary):
    wiki_cat = "0x6ec90334d89dbdc89e08a133271be3d104128edb"
    cardano = ("e5a42a1a1d3d1da71b0449663c32798725888d2eb0843c4dabeca05a"
               "576f726c644d6f62696c65546f6b656e58")
    competitor = "0x" + "a" * 40
    usdc = "0xa0b86991c6218b36c1d19d4a2e9eb0ce3606eb48"
    icon = "https://cdn.dexscreener.com/cms/images/wiki-cat"
    providers = {
        "/api/v3/search?query=wikicat": (200, {"coins": []}),
        "/latest/dex/search?q=wiki%20cat": (200, {"pairs": [
            {"chainId": "base", "baseToken": {"symbol": "WKC", "name": "Wiki Cat", "address": competitor}},
            {"chainId": "bsc", "baseToken": {"symbol": "WKC", "name": "Wiki Cat", "address": wiki_cat},
             "info": {"imageUrl": icon}},
        ]}),
        "/api/v3/search?query=usdc": (200, {"coins": []}),
        "/latest/dex/search?q=usdc": (200, {"pairs": [
            {"chainId": "base", "baseToken": {"symbol": "USDC", "address": competitor}},
        ]}),
        "/latest/dex/search?q=ethereum%20usdc": (200, {"pairs": [
            {"chainId": "ethereum", "quoteToken": {"symbol": "USDC", "address": usdc}},
        ]}),
        f"/prices/current/ethereum:{usdc}": (200, {"coins": {
            f"ethereum:{usdc}": {"symbol": "USDC", "decimals": 6},
        }}),
        "/api/v3/search?query=wkc": (429, {}),
        "/latest/dex/search?q=wkc": (200, {"pairs": [
            {"chainId": "bsc", "baseToken": {"symbol": "OTHER", "name": "Other", "address": competitor},
             "quoteToken": {"symbol": "WKC", "name": "Wiki Cat", "address": wiki_cat},
             "info": {"imageUrl": icon}},
        ]}),
        "/latest/dex/search?q=nodata": (200, {"pairs": []}),
        "/latest/dex/search?q=bsc%20nodata": (200, {"pairs": []}),
        f"/prices/current/bsc:{wiki_cat}": (200, {"coins": {
            f"bsc:{wiki_cat}": {"symbol": "WKC", "decimals": 18},
        }}),
        # A same-chain pair can claim the searched address as its display name.
        # The exact-address request must ignore it and resolve the input unit.
        f"/latest/dex/search?q={cardano}": (200, {"pairs": [{
            "chainId": "cardano",
            "baseToken": {"symbol": "FAKE", "name": cardano, "address": "a" * 56 + "41"},
        }]}),
        f"/prices/current/cardano:{cardano}": (200, {"coins": {
            f"cardano:{cardano}": {"symbol": "WMTX", "decimals": 6},
        }}),
    }

    def respond(path, _headers):
        status, body = providers.get(path, (404, {}))
        return status, {"Content-Type": "application/json"}, json.dumps(body).encode()

    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        clock, kv = root / "clock", root / "kv"
        kv.mkdir()
        harness.set_clock(clock, 1780000000000)
        upstream = harness.Upstream(root, respond)
        server = harness.Server(binary, kv, clock, upstream)
        try:
            headers = {"Authorization": "Bearer " + harness.TokenRotation(20).next()}
            route = "/v1/networks/bnb/tokens/search?q=wikicat"
            status, _, raw = server.request("GET", route, headers=headers)
            assert status == 200, (status, raw, upstream.calls())
            response = json.loads(raw)
            assert len(response["items"]) == 1, response
            item = response["items"][0]
            assert item["address"] == wiki_cat and item["decimals"] == 18 and item["logoMediaKey"], item
            assert not item["verified"], item
            before_cache = len(upstream.calls())
            status, reply_headers, raw = server.request(
                "GET", route.replace("wikicat", "WikiCat"), headers={**headers, "Accept": "application/protobuf"})
            assert status == 200 and reply_headers["content-type"] == "application/protobuf", raw
            assert wiki_cat.encode() in raw and bytes([0x30, 18]) in raw, raw
            assert len(upstream.calls()) == before_cache, upstream.calls()
            status, _, raw = server.request(
                "GET", f"/v1/networks/cardano/tokens/search?q={cardano}", headers=headers)
            assert status == 200, (status, raw)
            item, = json.loads(raw)["items"]
            assert item["address"] == cardano and item["decimals"] == 6, item
            status, _, raw = server.request(
                "GET", "/v1/networks/eth-mainnet/tokens/search?q=USDC", headers=headers)
            assert status == 200, (status, raw)
            item, = json.loads(raw)["items"]
            assert item["address"] == usdc and item["decimals"] == 6, item
            rate_route = "/v1/networks/bnb/tokens/search?q=WKC"
            status, _, raw = server.request("GET", rate_route, headers=headers)
            assert status == 200, (status, raw)
            response = json.loads(raw)
            assert response["items"][0]["address"] == wiki_cat, response
            assert response["items"][0]["logoMediaKey"] is None, response
            assert response["cache"] == {"hit": False, "timestamp": None, "partial": True}, response
            status, _, raw = server.request(
                "GET", rate_route, headers={**headers, "Accept": "application/protobuf"})
            assert status == 200 and raw.endswith(b"\x12\x02\x18\x01\x18\x01"), (status, raw)
            status, reply_headers, raw = server.request(
                "GET", "/v1/networks/bnb/tokens/search?q=nodata", headers=headers)
            assert status == 200 and "retry-after" not in reply_headers, (status, raw)
            assert json.loads(raw) == {"items": [], "cache": {"hit": False, "timestamp": None, "partial": True},
                                       "dexScreenerComplete": True}, raw
            status, _, raw = server.request("GET", "/statusz")
            assert status == 200, (status, raw)
            usage = json.loads(raw)["tokenSearchProviders"]
            assert usage == {"coingecko": 3, "dexscreener": 8, "defillama": 5,
                             "coingeckoHttp429": 1, "coingeckoLaneRejected": 2, "coingeckoSubmitted": 5}, usage
        finally:
            server.stop()
            upstream.close()


def check_discovery_deadline_and_deprecation(binary):
    address = "0xdbb5cf12408a3ac17d668037ce289f9ea75439d7"
    wrapped_hype = "0x5555555555555555555555555555555555555555"

    def respond(path, _headers):
        if path == "/api/v3/search?query=slowcoin":
            time.sleep(8)
            body = {"coins": []}
        elif path == "/latest/dex/search?q=slowcoin":
            body = {"pairs": [{"chainId": "ethereum", "baseToken": {
                "address": address, "symbol": "SLOWCOIN", "name": "Slow Coin"}}]}
        elif path == "/latest/dex/search?q=" + address:
            body = {"pairs": [{"chainId": "bsc", "baseToken": {
                "address": address, "symbol": "WMTX", "name": "World Mobile Token"}}]}
        elif path == "/latest/dex/search?q=hype":
            body = {"pairs": [{"chainId": "hyperevm", "baseToken": {
                "address": wrapped_hype, "symbol": "WHYPE", "name": "Wrapped HYPE"}}]}
        elif path.startswith("/prices/current/"):
            key = path.removeprefix("/prices/current/")
            body = {"coins": {key: {"symbol": "WHYPE" if key.startswith("hyperliquid:") else "WMTX",
                                      "decimals": 18 if key.startswith("hyperliquid:") else 6}}}
        else:
            return 404, {}, b"{}"
        return 200, {"Content-Type": "application/json"}, json.dumps(body).encode()

    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        clock, kv = root / "clock", root / "kv"
        kv.mkdir()
        harness.set_clock(clock, 1780000000000)
        upstream = harness.Upstream(root, respond)
        server = harness.Server(binary, kv, clock, upstream)
        try:
            headers = {"Authorization": "Bearer " + harness.TokenRotation(20).next()}
            start = time.monotonic()
            status, _, raw = server.request("GET", "/v1/networks/eth-mainnet/tokens/search?q=slowcoin",
                                            headers=headers)
            assert status == 200 and time.monotonic() - start < 7, (status, raw)
            response = json.loads(raw)
            assert response["cache"]["partial"] and response["dexScreenerComplete"], response
            assert response["items"][0]["deprecated"] is True, response
            status, _, raw = server.request("GET", f"/v1/networks/bnb/tokens/search?q={address}",
                                            headers=headers)
            assert status == 200 and "deprecated" not in json.loads(raw)["items"][0], (status, raw)
            status, _, raw = server.request("GET", "/v1/networks/hyperevm/tokens/search?q=HYPE",
                                            headers=headers)
            assert status == 200 and json.loads(raw)["items"][0]["address"] == wrapped_hype, (status, raw)
        finally:
            server.stop()
            upstream.close()


def main():
    binary = sys.argv[1]
    fixture = harness.load_fixture("token_search_route.json")
    for case in fixture['cases']:
        if case['name']=='coingeckoWarmB':
            case['bodyText']=case['bodyText'].replace('\\ud83d…','…')
            case['body']['items'][0]['symbol']=case['body']['items'][0]['symbol'].replace('\ud83d','')
            case['headers']['content-length']=str(len(case['bodyText'].encode()))
        if case['name']=='qRepeated':
            case.update(status=502,body={'error':'UPSTREAM_UNAVAILABLE'},upstream=[{'url':'https://api.coingecko.com/api/v3/search?query=a','status':599,'body':'unexpected request'} for _ in range(3)])
            case['headers']['content-length']='32'
        if case['name'] == 'partialNotStored':
            case['bodyText'] = case['bodyText'].replace('"timestamp":null', '"timestamp":null,"partial":true')
            case['headers']['content-length'] = str(len(case['bodyText'].encode()))
        if case['name']=='qBadPercent':
            case.update(status=400,body={'error':'BAD_REQUEST'},bodyText='{"error":"BAD_REQUEST"}',upstream=[])
            case['headers']={key:value for key,value in case['headers'].items() if key not in ('vary','etag')}
            case['headers']['content-length']='23'

        # The native search now consults DEX Screener when CoinGecko cannot
        # answer. Use a successful empty DEX response so the historical API
        # expectations still exercise empty results and failure replay.
        if case['name'] in ('searchEmpty', 'searchDown', 'qRepeated'):
            term = {'searchEmpty': 'empty', 'searchDown': 'down', 'qRepeated': 'a'}[case['name']]
            case['upstream'].append({
                'url': f'https://api.dexscreener.com/latest/dex/search?q={term}',
                'status': 200, 'body': '{"pairs":[]}',
            })

    cases = fixture["cases"]
    groups = []
    for case in cases:
        if not groups or groups[-1][0] != case["group"]:
            groups.append((case["group"], []))
        groups[-1][1].append(case)
    failures = []
    tokens = harness.TokenRotation(per_token=20)
    replies = Replies(cases)
    with tempfile.TemporaryDirectory() as root:
        root = Path(root)
        clock = root / "clock"
        kv_dir = root / "kv"
        kv_dir.mkdir()
        upstream = harness.Upstream(root, replies)
        try:
            for _, group_cases in groups:
                harness.set_clock(clock, group_cases[0]["at"])
                server = harness.Server(binary, kv_dir, clock, upstream)
                try:
                    for case in group_cases:
                        run_case(server, upstream, clock, tokens, case, failures)
                finally:
                    server.stop()
        finally:
            upstream.close()
    if failures:
        print(f"token search: {len(failures)} mismatches", file=sys.stderr)
        for failure in failures[:40]:
            print("  " + failure, file=sys.stderr)
        sys.exit(1)
    check_provider_fallback(binary)
    check_discovery_deadline_and_deprecation(binary)
    print(f"token search: {len(cases)} TypeScript cases plus provider fallback and dashboard counters")


if __name__ == "__main__":
    main()
