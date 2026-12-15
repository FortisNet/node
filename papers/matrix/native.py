"""Validate the three-arm native ARM64 guest study and compute medians."""
import csv
from decimal import Decimal, ROUND_HALF_UP
import math
import statistics
from pathlib import Path

MODES = ('kernel', 'wireguard', 'fortiswire')
CASES = (('burst', 0, 64), ('rtt', 64, 1), ('burst', 64, 64), ('burst', 1400, 64))
SIZES = (64, 128, 256, 512, 1024, 1400)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def read(path):
    with path.open() as stream:
        rows = list(csv.DictReader(stream))
    expected = [(trial, case, mode) for trial in range(1, 4) for case in CASES
                for mode in MODES[trial-1:]+MODES[:trial-1]]
    require(len(rows) == len(expected), 'expected 36 boots')
    groups = {}
    for row, (trial, case, mode) in zip(rows, expected):
        fields = (row['case'], int(row['inner_size']), int(row['width']))
        require((int(row['trial']), fields, row['mode']) == (trial, case, mode), 'run order')
        n = int(row['packets'])
        require(n > 0 and n % (2 if case[2] == 1 else case[2]) == 0, 'incomplete exchange')
        total = n*case[1] if case[1] else n//6*sum(SIZES)+sum(SIZES[:n % 6])
        require(total == int(row['inner_bytes']) < int(row['lo_tx_bytes']), 'traffic accounting')
        if mode == 'kernel':
            require(int(row['lo_tx_bytes']) == total + 55*n, 'single-record wire size')
        elapsed = float(row['seconds'])
        rate = float(row['gbps'])
        require(1.5 <= elapsed < 1.6 and math.isclose(rate, total*8e-9/elapsed, abs_tol=0.00001), 'rate')
        cores = float(row['vm_cores']) - float(row['idle_cores'])
        require(0 < cores <= 4 and 0 <= float(row['idle_cores']) < 0.1, 'CPU')
        q = [float(row[key+'_us']) for key in ('p50','p95','p99')]
        require(0 < q[0] <= q[1] <= q[2] < 1500000, 'quantiles')
        available = [int(row['available_'+k]) for k in ('before','after')]
        require(all(0 < x < 2**30 for x in available), 'guest memory')
        groups.setdefault((case,mode), []).append((rate, cores, cores/rate, q[0], q[2],
                                                 (available[0]-available[1])/2**20))
    return {k: tuple(statistics.median(col) for col in zip(*v)) for k,v in groups.items()}


def cells(result, case, field, digits):
    def fmt(value):
        return str(Decimal(str(value)).quantize(Decimal(1).scaleb(-digits), rounding=ROUND_HALF_UP))
    return [fmt(result[CASES[case], mode][field]) for mode in ('kernel','fortiswire','wireguard')]


def change(result, case, field):
    kernel, app = (result[CASES[case], mode][field] for mode in ('kernel','fortiswire'))
    return 100*(kernel/app-1)


def paper_rows(result):
    for label, case, field, digits in (
            ('Mixed (Gbit/s)',0,0,3), ('64 B (Gbit/s)',2,0,3),
            ('1,400 B (Gbit/s)',3,0,3), ('Mixed busy cores',0,1,2),
            (r'64 B RTT p50 ($\mu$s)',1,3,2), (r'Mixed p99 ($\mu$s)',0,4,2),
            (r'64 B burst p99 ($\mu$s)',2,4,2), ('Mixed RAM drop (MiB)',0,5,2)):
        delta = f'${change(result,case,field):+.1f}'+r'\%$'
        yield '&'.join([label]+cells(result,case,field,digits)+[delta])+r'\\'


def check_paper(result):
    source = (Path(__file__).resolve().parents[1]/'source-index.tex').read_text()
    require('\n'.join(paper_rows(result)) in source, 'stale native performance table')
    require(f'{change(result,3,0):.1f}'+r'\% higher burst throughput' in source and
            f'{-change(result,1,3):.1f}'+r'\% lower median' in source, 'stale kernel comparison')
    k, u, w = (result[CASES[0], mode][0] for mode in ('kernel','fortiswire','wireguard'))
    require(f'{100*(k/u-1):.1f}'+r'\% more throughput' in source and
            f'{k/w:.2f}'+r'\times$ the throughput' in source, 'stale native performance claim')


if __name__ == '__main__':
    read(Path(__file__).with_name('native-first.csv'))
    result = read(Path(__file__).with_name('native.csv'))
    check_paper(result)
    print('ARM64, Gbit/s, busy cores, cores per Gbit/s, p50 and p99 us, guest available MiB consumed')
    for (case, mode), values in result.items():
        print(case, mode, *(f'{x:.4f}' for x in values))
    for ref in ('fortiswire','wireguard'):
        a, b = (result[CASES[0],mode] for mode in ('kernel', ref))
        latency = 1-result[CASES[1],'kernel'][3]/result[CASES[1],ref][3]
        print(ref, f'mixed speed ratio {a[0]/b[0]:.3f}, cores saved {1-a[1]/b[1]:.1%}, '
                   f'RTT reduction {latency:.1%}')
