"""Keep the native ARM64 matrix and emulated x86-64 diagnostic separate."""
import csv
import statistics as stats
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
if (HERE.parent / 'evidence').is_dir():
    ROOT = HERE.parent / 'evidence'
sys.path.insert(0, str(ROOT / 'vpn/bench'))
from compare_report import summarize


def rows(name):
    with (HERE/name).open() as f:
        return list(csv.DictReader(f))


def check(condition, description):
    if not condition:
        raise ValueError(description)


def arm():
    data = rows('offload-arm.csv')
    results = list(summarize(data))
    keys = ('trial', 'case', 'inner_size', 'width', 'packets')
    expected = {tuple(r[k] for k in keys): int(r['inner_bytes']) for r in data if r['mode']=='fortiswire'}
    switches = []
    for row in rows('offload-io.csv'):
        count = int(row['packets'])
        size = expected.pop(tuple(row[k] for k in keys))
        check(size == int(row['rchar']) == int(row['wchar']), 'TUN byte counters')
        check(int(row['syscr']) >= count and int(row['syscw']) == count, 'read/write counters')
        check(int(row['cycles']) == -1 or int(row['cycles']) > 0, 'cycle counter')
        check(min(int(row[k]) for k in ('voluntary','involuntary')) >= 0, 'scheduler')
        if (row['case'],row['inner_size'],row['width']) == ('burst','0','64'):
            switches.append((int(row['voluntary'])+int(row['involuntary']))*1000/count)
    check(not expected and len(switches)==3, 'incomplete worker counters')
    print('ARM64 LinuxKit mixed 64, three-run medians')
    mixed = {}
    for r in results:
        if (r['case'],r['size'],r['width']) == ('burst','mixed',64):
            mixed[r['mode']] = r['gbps']
            print(r['mode'], *(f'{k}={r[k]:.4f}' for k in ('gbps','net_cores','p99_us','delta_mib')))
    check(round(mixed['fortiswire']/mixed['wireguard'], 2) == 2.60, 'published ARM ratio')
    print('FortisWire context switches/1000 packets',round(stats.median(switches),2))


def guest():
    data = rows('offload-guest.csv')
    order = ('tun','kernel','kernel','tun')
    check(len(data)==16,'four guest boots required')
    for boot,first in enumerate(order,1):
        group = data[(boot-1)*4:boot*4]
        modes = ['tun','kernel'] if first=='tun' else ['kernel','tun']
        for row,(mode,size) in zip(group,[(m,n) for m in modes for n in (64,1400)]):
            check((int(row['boot']),row['mode'],int(row['inner_size']),int(row['samples'])) ==
                  (boot,mode,size,512), 'unexpected order or count')
            check(0<int(row['p50_ns'])<=int(row['p99_ns']), 'invalid quantile')
    print('Emulated x86-64 guest, median of four per-boot statistics in microseconds')
    for size in ('64','1400'):
        medians = {}
        for mode in ('tun','kernel'):
            group = [r for r in data if r['inner_size']==size and r['mode']==mode]
            medians[mode] = [stats.median(int(r[q]) for r in group)/1000
                             for q in ('p50_ns','p99_ns')]
            print(size, mode, *(round(x,2) for x in medians[mode]))
        saving = 100*(1-medians['kernel'][0]/medians['tun'][0])
        print('Median latency reduction', round(saving,1), '%')
        check(round(saving,1) == {'64':29.3,'1400':23.8}[size], 'published latency change')
        for boot in range(1,5):
            pair = {r['mode']:r for r in data if r['inner_size']==size and int(r['boot'])==boot}
            for q in ('p50_ns','p99_ns'):
                slower = int(pair['kernel'][q]) > int(pair['tun'][q])
                check(slower == ((size,boot,q)==('1400',2,'p99_ns')), 'paired comparison')


if __name__ == '__main__':
    arm()
    guest()
