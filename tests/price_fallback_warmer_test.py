#!/usr/bin/env python3
"""Core and contract background refresh must bypass a quota-blocked primary."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from urllib.parse import parse_qs, urlsplit
import tls_ca

with tempfile.TemporaryDirectory(prefix='fortis-fallback-warmer-') as temporary:
    root = Path(temporary)
    ca, cert, key, _ = tls_ca.create_certificates(root, 'DNS:localhost')
    paths = []
    healthy = False
    markets = {
        'XBTUSD': 'XXBTZUSD', 'ETHUSD': 'XETHZUSD', 'BNBUSD': 'BNBUSD',
        'XRPUSD': 'XXRPZUSD', 'SOLUSD': 'SOLUSD', 'ALGOUSD': 'ALGOUSD',
        'TRXUSD': 'TRXUSD', 'AVAXUSD': 'AVAXUSD', 'TONUSD': 'TONUSD',
        'DOGEUSD': 'XDGUSD', 'ADAUSD': 'ADAUSD', 'DOTUSD': 'DOTUSD',
        'LINKUSD': 'LINKUSD', 'LTCUSD': 'XLTCZUSD', 'BCHUSD': 'BCHUSD', 'XLMUSD': 'XXLMZUSD',
    }
    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            paths.append(self.path)
            if self.path.startswith('/0/public/Trades?'):
                pair = parse_qs(urlsplit(self.path).query)['pair'][0]
                key = markets[pair]
                body = json.dumps({'error': [], 'result': {
                    key: [['3.5', '10', time.time(), 'b', 'm', '']], 'last': '1',
                }}).encode()
                status = 200
            elif self.path.startswith('/prices/current/'):
                assert not self.headers.get('x-cg-demo-api-key')
                assert not self.headers.get('x-cg-pro-api-key')
                coins = self.path.removeprefix('/prices/current/').split(',')
                body = json.dumps({'coins': {coin: {'price': 2.5, 'timestamp': time.time(), 'confidence': .99} for coin in coins if coin.startswith('ethereum:')}}).encode()
                status = 200
            elif self.path.startswith('/api/v3/simple/price?'):
                ids = parse_qs(urlsplit(self.path).query)['ids'][0].split(',')
                if healthy:
                    status = 200
                    body = json.dumps({coin: {'usd': 3.25, 'last_updated_at': int(time.time())}
                                       for coin in ids}).encode()
                else:
                    status, body = 503, b'{"error":"CoinGecko fixture unavailable"}'
            else:
                assert self.path.startswith('/api/v3/simple/'), self.path
                status, body = 429, b'{"status":{"error_code":10006}}'
            self.send_response(status)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            try: self.wfile.write(body)
            except OSError: pass
        def log_message(self, *_): pass
    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        binary = [sys.argv[1], str(server.server_port), str(ca)]
        completed = subprocess.run([*binary, 'outage'], timeout=45)
        assert completed.returncode == 0, paths
        healthy = True
        completed = subprocess.run([*binary, 'popular'], timeout=50)
        assert completed.returncode == 0, paths
        fallback = [path for path in paths if path.startswith('/prices/current/')]
        assert any(path.startswith('/api/v3/simple/price?') for path in paths), paths
        assert all(any(f'pair={pair}&' in path for path in paths)
                   for pair in ('XBTUSD', 'ETHUSD', 'BNBUSD', 'XRPUSD', 'SOLUSD', 'ALGOUSD', 'DOGEUSD')), paths
        assert sum('ethereum:0xa0b86991c6218b36c1d19d4a2e9eb0ce3606eb48' in path for path in fallback) >= 2, paths
        paths.clear()
        completed = subprocess.run([*binary, 'selected'], timeout=25)
        assert completed.returncode == 0, paths
        coins = {coin for path in paths if path.startswith('/api/v3/simple/price?')
                 for coin in parse_qs(urlsplit(path).query)['ids'][0].split(',')}
        assert coins == {'ethereum', 'usd-coin'}, paths
        pairs = {parse_qs(urlsplit(path).query)['pair'][0]
                 for path in paths if path.startswith('/0/public/Trades?')}
        assert pairs == {'ETHUSD'}, paths
        print('Quota-independent and operator-selected proactive refresh passed.')
    finally:
        server.shutdown(); server.server_close(); thread.join(timeout=2)
