"""Validate all three local experiments and typeset their trial medians."""
import csv
import sys
from pathlib import Path
from statistics import median

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import analyse
import compare_report as cr

SIZES = (0, *cr.MIX)
MODES = ("wireguard", "single", "packed")


def data(name):
    with (HERE / name).open() as f:
        return list(csv.DictReader(f))


def table(name, rows):
    return "\\newcommand{\\" + name + "}{%\n" + "".join(
        " & ".join(row) + r" \\" + "\n" for row in rows) + "}\n"


def bursts():
    results = {}
    allowed = cr.CASES
    try:
        cr.CASES = tuple(("burst", n, 64) for n in SIZES)
        for r in data("results.csv"):
            mode = r["mode"]
            size = int(r["inner_size"])
            r["mode"] = "wireguard" if mode == "wireguard" else "fortiswire"
            _, trial, v = cr.validate(r)
            k = analyse.accounting(r)
            key = size, mode, trial
            analyse.check(mode in MODES and key not in results, "invalid burst")
            analyse.check(mode != "single" or k == 1, "one member expected")
            results[key] = (v["gbps"], v["p99_us"], v["net_cores_per_gbps"], k, v["pps"])
    finally:
        cr.CASES = allowed
    rows = []
    for size in SIZES:
        def m(mode, index=0):
            return median(results[size, mode, i][index] for i in range(1, 4))
        w, s, p = [m(mode) for mode in MODES]
        rows.append([str(size or "Mixed"), f"{w:.3f}", f"{s:.3f}", f"{p:.3f}",
                     f"{p/s:.2f}", f"{m('packed',3):.2f}", f"{m('packed',4)/1000:.0f}",
                     f"{m('packed',1):.1f}", f"{m('packed',2):.2f}"])
    return table("burstsweep", rows)


def sessions():
    samples = data("clients.csv")
    analyse.check(len(samples) == 18, "incomplete session matrix")
    rows = []
    for n in (100, 1000, 10000):
        for a in (n//10, n):
            group = []
            for r in samples:
                v = {k: int(x) for k, x in r.items()}
                if (v["connected"], v["active"]) != (n, a):
                    continue
                analyse.check(v["rounds"] == 16 and v["packet_bytes"] == 256 and
                              min(v.values()) > 0 and v["p99_ns"] >= v["p50_ns"], "bad sample")
                packets = 2*a*v["rounds"]
                group.append([(v[phase+"_rss"]-v["base_rss"])/2**20
                              for phase in ("reserved", "idle", "active")] +
                             [v["setup_us"]/1e6, packets*256*8/v["wall_us"]/1000,
                              v["server_cpu_us"]/packets, v["p99_ns"]/1000])
            analyse.check(len(group) == 3, "three session trials required")
            rows.append([f"{n:,}", f"{a:,}"] + [f"{median(x):.3f}" for x in zip(*group)])
    return table("sessionsweep", rows)


def grants():
    samples = data("registry.csv")
    values = {(int(r["trial"]), int(r["registered"])): int(r["grant_us"]) for r in samples}
    analyse.check(len(samples) == len(values) == 12 and min(values.values()) > 0, "registry")
    rows = []
    for n in (1, 8, 16, 32):
        times = [values[t, n]/1000 for t in range(1, 4)]
        rows.append([str(n), *(f"{x:.2f}" for x in times), f"{median(times):.2f}",
                     f"{median(times)/n:.2f}"])
    return table("grantsweep", rows)


if __name__ == "__main__":
    print(bursts()+sessions()+grants(), end="")
