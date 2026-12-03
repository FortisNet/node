"""Retarget captured provider URLs to the native quote-observation contract.

Add the observation field to captured CoinGecko simple-price and token-price
request URLs while preserving the captured payloads and integrity hashes.
"""
from urllib.parse import parse_qs, urlsplit, urlunsplit


def observation_url(url):
    parts = urlsplit(url)
    simple = parts.path in ('/api/v3/simple/price', '/simple/price')
    token = parts.path.startswith(('/api/v3/simple/token_price/', '/simple/token_price/'))
    if not (simple or token) or 'include_last_updated_at' in parse_qs(parts.query, keep_blank_values=True):
        return url
    query = parts.query + ('&' if parts.query else '') + 'include_last_updated_at=true'
    return urlunsplit(parts._replace(query=query))


def retarget(value):
    if isinstance(value, dict):
        for key, item in value.items():
            if key in ('body', 'json', 'response', 'responseBody'):
                continue
            if key in ('url', 'path') and isinstance(item, str):
                value[key] = observation_url(item)
            elif key == 'upstreamCalls' and isinstance(item, list):
                value[key] = [observation_url(call) if isinstance(call, str) else call for call in item]
            elif isinstance(item, (dict, list)):
                retarget(item)
    elif isinstance(value, list):
        for item in value:
            retarget(item)
    return value
