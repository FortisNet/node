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
            for path in ('/dashboard/host','/dashboard/vpn','/observations.json','/observations.json?health=1','/observations.json?step=5&token=observation-fixture'):
                for method in ('GET','HEAD'):
                    assert raw(port,path,method)[0]==401
                    assert raw(port,path,method,headers={'Authorization':'Bearer bad','X-Real-IP':'127.0.0.1'})[0]==401
            for path in ('/dashboard/host', '/dashboard/vpn'):
                status, _, body = request(port, path)
                assert status == 200 and b'Probe loss' in body
                assert request(port, path, 'HEAD')[2] == b''
            health='/observations.json?health=1'
            assert json.loads(request(port,health)[2])==dict(version=0)
            fixture=dict(version=1,time=int(time.time()),trusted=0,holdover=1,isolated=4,expiryPaused=1,corrections=0,bytes=500000,budget=50000000,
                         pages=3,oldest=0,newest=0,missing=2,samples=98,errors=1,retried=1,pending=0,
                         discarded=0,recovered=0,dailyPageBytes=-1)
            (public/'recorder-health.json').write_text(json.dumps(fixture))
            assert json.loads(request(port,health)[2])==fixture
            for query in ['step=60&page=49','step=300&page=73','step=3600&page=7','step=86400&page=2','step=86400&page=32','step=6', 'page=13', 'step=300&page=217', 'step=..%2Fetc', 'page=-1']:
                assert request(port, '/observations.json?' + query)[0] == 400
            def read():
                status, _, body = request(port, '/observations.json')
                assert status == 200
                return json.loads(body)
            # Simulate a stopped or old recorder with expired rows still on disk.
            today=int(time.time())//86400
            for day in (today-32,today-2):
                gen=day//120
                stamps=[x*86400 for x in (today-32,today-2,today+1) if x//120==gen]
                path=public / f'metrics-86400-{gen%32}.json'
                doc=dict(version=1,step=86400,generation=gen,points=[[x,1] for x in stamps])
                path.write_text(json.dumps(doc,separators=(',',':')))
                status,_,payload=request(port,f'/observations.json?step=86400&page={today//120-gen}')
                assert status==200
                assert json.loads(payload)['points']==[[x,1] for x in stamps if x==(today-2)*86400]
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
