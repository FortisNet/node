"""Replay CoinGecko oracles behind a DefiLlama fixture with no usable quotes."""
import re
import time
from urllib.parse import parse_qs, urlsplit

CHAINS = {'eth-mainnet': 'ethereum', 'eip155:1': 'ethereum', 'base': 'base', 'eip155:8453': 'base',
          'bnb': 'bsc', 'eip155:56': 'bsc', 'arbitrum': 'arbitrum', 'eip155:42161': 'arbitrum',
          'polygon': 'polygon', 'eip155:137': 'polygon', 'optimism': 'optimism', 'eip155:10': 'optimism',
          'avalanche': 'avax', 'eip155:43114': 'avax', 'cronos': 'cronos', 'eip155:25': 'cronos',
          'xdc': 'xdc', 'eip155:50': 'xdc'}

def fallback_key(raw):
    value = raw.strip().lower()
    if re.fullmatch(r'[a-z0-9][a-z0-9-]{0,99}', value): return 'coingecko:' + value
    network, separator, address = value.partition(':erc20:')
    if separator and network in CHAINS and re.fullmatch(r'0x[0-9a-f]{40}', address):
        return CHAINS[network] + ':' + address
    return None

def empty_fallback_reply(handler, path, observed, lock):
    if not path.startswith('/prices/current/'): return False
    assert not handler.headers.get('x-cg-demo-api-key'), 'CoinGecko credential leaked to fallback'
    assert not handler.headers.get('x-cg-pro-api-key'), 'CoinGecko credential leaked to fallback'
    keys = path.removeprefix('/prices/current/').split(',')
    assert 1 <= len(keys) <= 16 and len(keys) == len(set(keys)), path
    assert len(path.encode()) <= 2048, path
    with lock: observed.append(path)
    body = b'{"coins":{}}'
    handler.send_response(200)
    handler.send_header('Content-Type', 'application/json')
    handler.send_header('Content-Length', str(len(body)))
    handler.send_header('Connection', 'close')
    handler.end_headers()
    try: handler.wfile.write(body)
    except OSError: pass
    handler.close_connection = True
    return True

def assert_defillama_for_case(upstream, case, index, name, coingecko_requests):
    request = case['request']
    ids = request.get('ids', request.get('concurrentIds', []))
    allowed = {key for raw in ids if (key := fallback_key(raw))}
    expected = set()
    for entry in coingecko_requests:
        url = urlsplit(entry['url'])
        query = parse_qs(url.query)
        if query.get('vs_currencies') != ['usd']:
            continue
        if url.path.endswith('/simple/price'):
            expected.update(f'coingecko:{coin}' for coin in query['ids'][0].split(','))
        elif '/simple/token_price/' in url.path:
            addresses = set(query['contract_addresses'][0].split(','))
            expected.update(key for key in allowed if key.split(':', 1)[1] in addresses)
    expected.intersection_update(allowed)
    if 'bsc:0x6ec90334d89dbdc89e08a133271be3d104128edb' in allowed or 'coingecko:wiki-cat' in allowed:
        allowed.add('coingecko:tether')
    deadline = time.monotonic() + 10
    while True:
        with upstream.lock:
            calls = list(upstream.fallback_observed[index:])
        keys = [key for path in calls for key in path.removeprefix('/prices/current/').split(',')]
        if expected.issubset(keys) or time.monotonic() >= deadline:
            break
        time.sleep(.01)
    assert expected.issubset(keys) and set(keys).issubset(allowed), (name, keys, expected, allowed)
    assert len(keys) == len(set(keys)), (name, keys)
    return index + len(calls)
