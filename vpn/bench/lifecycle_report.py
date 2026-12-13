"""Validate a complete local lifecycle run. No production pass/fail inference."""
from collections import defaultdict
import csv
from pathlib import Path
from statistics import median
import sys


def load(path):
    with path.open(newline="") as data:
        return [{k: v if k == "mode" else int(v) for k, v in row.items()}
                for row in csv.DictReader(data)]


def report(churn, dispatch):
    if len(churn) != 3:
        raise ValueError("expected three churn runs")
    for r in churn:
        if (r["peers"], r["idle_s"], r["renewals"], r["delivered"]) != (512, 60, 8192, 9216):
            raise ValueError("incomplete churn workload")
        if r["base_fds"] != r["final_fds"] or r["live_fds"] != r["base_fds"] + 1024:
            raise ValueError("descriptor drift")
        if not 0 < r["initial_peak_kib"] <= r["final_peak_kib"]:
            raise ValueError("invalid peak RSS")
    samples = defaultdict(list)
    for r in dispatch:
        n = r["active"]
        if (r["mode"] not in ("poll", "epoll") or n not in (1, 10, 100, 1000)
                or r["peers"] != 1000 or r["rounds"] != max(64, 10000 // n)
                or r["receive_cpu_ns"] <= 0):
            raise ValueError("incompatible dispatch sample")
        samples[n, r["mode"]].append(r["receive_cpu_ns"] / (1000 * n * r["rounds"]))
    if len(samples) != 8 or any(len(group) != 3 for group in samples.values()):
        raise ValueError("expected three runs per dispatch configuration")
    initial = median(r["initial_peak_kib"] for r in churn) / 1024
    final = median(r["final_peak_kib"] for r in churn) / 1024
    lines = [
        "# Local lifecycle results",
        "",
        "All three runs returned to their starting descriptor counts after 8,192 renewals each. "
        f"Median combined peak RSS was {initial:.2f} MiB after setup and {final:.2f} MiB by teardown.",
        "",
        "Median receive thread CPU per packet with 1,000 connected sessions. Negative change means less CPU.",
        "",
        "| Ready | poll µs | epoll µs | Change |",
        "|---:|---:|---:|---:|",
    ]
    for n in (1, 10, 100, 1000):
        a, b = (median(samples[n, mode]) for mode in ("poll", "epoll"))
        lines.append(f"| {n:,} | {a:.3f} | {b:.3f} | {100 * (b/a - 1):+.1f}% |")
    return "\n".join(lines)


if __name__ == "__main__":
    root = Path(sys.argv[1])
    print(report(load(root / "churn.csv"), load(root / "dispatch.csv")))
