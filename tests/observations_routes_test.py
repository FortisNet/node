"""Test the OS boundary on inherited loopback listeners and disposable storage."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from operations_routes_test import request as raw, start, stop

def request(port, path, method="GET"):
    return raw(port,path,method,headers={"Authorization":"Bearer observation-fixture"})


def page(directory, generation, active):
    row = [int(time.time()) // 5 * 5 - 5] + [None] * 119
    row[1], row[28], row[29], row[43] = 14, int(active), 0 if active else None, int(active)
    row[44], row[45] = (1, 2) if active else (None, None)
    doc = dict(version=1, step=5, generation=generation, points=[row])
    path = directory / f'metrics-5-{generation % 13}.json'
    path.write_text(json.dumps(doc, separators=(',', ':')))


def main():
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        public = root / "public"
        public.mkdir()
        proc, port = start(sys.argv[1], root / "kv", {
            "METRICS_TOKEN":"observation-fixture","FORTIS_RELEASE_STATUS_DIR": str(public), "FORTIS_NATIVE_ADDRESS_CANARY": "0"})
        try:
            for path in ('/dashboard/host','/dashboard/vpn','/observations.json','/observations.json?step=5&token=observation-fixture'):
                for method in ('GET','HEAD'):
                    assert raw(port,path,method)[0]==401
                    assert raw(port,path,method,headers={'Authorization':'Bearer bad','X-Real-IP':'127.0.0.1'})[0]==401
            for path in ('/dashboard/host', '/dashboard/vpn'):
                status, _, body = request(port, path)
                assert status == 200 and b'Probe loss' in body
                assert request(port, path, 'HEAD')[2] == b''
            for query in ['step=60&page=49','step=86400&page=32','step=6', 'page=13', 'step=300&page=217', 'step=..%2Fetc', 'page=-1']:
                assert request(port, '/observations.json?' + query)[0] == 400
            def read():
                status, _, body = request(port, '/observations.json')
                assert status == 200
                return json.loads(body)
            g = read()['generation']
            assert not read()['points']
            page(public, g - 13, True)
            assert not read()['points']
            page(public, g, True)
            assert read()['points'][0][29] == 0
            if os.environ.get("OBS_BROWSER"):
                subprocess.run(['node', 'tests/observations_browser.cjs', str(port)], check=True)
            page(public, g, False)
            assert read()['points'][0][29] is None
            if os.environ.get("OBS_BROWSER"):
                subprocess.run(['node', 'tests/observations_browser.cjs', str(port), 'off'], check=True)
            if len(sys.argv)>2:
                for path in public.glob('metrics-*'):
                    path.unlink()
                for path in Path(sys.argv[2]).glob('metrics-*.json'):
                    (public / path.name).write_bytes(path.read_bytes())
                rows = [r for age in range(13) for r in json.loads(request(port, '/observations.json?page='+str(age))[2])['points']]
                assert len(rows)>=10 and any(r[2] is not None and r[28]==1 and r[43]==1 for r in rows)
                print('Replayed', len(rows), 'London samples')
        finally:
            stop(proc)


if __name__ == '__main__':
    main()
