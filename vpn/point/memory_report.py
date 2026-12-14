"""Validate the paired Linux point worker runs and print medians."""
import csv
import statistics
import sys
from pathlib import Path


def summarize(rows, names):
    groups = {name: [] for name in names}
    expected = [(trial, name) for trial in range(1, 7)
                for name in (names if trial % 2 else reversed(names))]
    for row, key in zip(rows, expected, strict=True):
        name = row["build"]
        if (int(row["trial"]), name) != key:
            raise ValueError("unexpected trial, build or order")
        sample = tuple(int(row[k]) for k in (
            "server_stack_kib", "client_stack_kib", "pair_p50_ns", "pair_p99_ns", "workers_cpu_us"))
        if min(sample) <= 0 or sample[2] > sample[3]:
            raise ValueError("invalid stack, latency or CPU sample")
        groups[name].append(sample)
    for name, samples in groups.items():
        server, client, p50, p99, cpu = map(statistics.median, zip(*samples))
        yield name, server, client, p50 / 1000, p99 / 1000, cpu / 1000


if __name__ == "__main__":
    root = Path(sys.argv[1])
    print("run,build,server_stack_kib,client_stack_kib,p50_us,p99_us,workers_cpu_ms")
    runs = {"memory": ("before", "after"), "native": ("aes128", "chacha"), "neon": ("aes128", "chacha")}
    if (root / "pinned.csv").exists():
        runs["pinned"] = ("before", "after")
    for run, names in runs.items():
        with (root / (run + ".csv")).open(newline="") as source:
            for result in summarize(csv.DictReader(source), names):
                print(run, *result, sep=",")
