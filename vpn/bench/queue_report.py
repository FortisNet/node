"""Validate the isolated FortisWire queue matrix and render paired results."""
import csv
from itertools import product
from pathlib import Path
from statistics import median
import sys

CASES = {
    (1, 1): ("Ping-pong", 4096, 4621584),
    (64, 1): ("One flow", 1536, 55443456),
    (64, 64): ("64 flows", 1536, 55443456),
    (32, 32): ("32 flows in each direction", 1536, 55443456),
}
CONFIGS = list(product((1, 2, 3), (0, 1), (0, 1)))


def load(path):
    with path.open(newline="") as stream:
        return [{k: int(v) for k, v in row.items()} for row in csv.DictReader(stream)]


def metrics(row):
    wall = row["wall_ns"]
    worker = row["worker_ns"]
    if not (wall > 0 and worker >= row["max_lane_ns"] > 0 and row["generator_ns"] > 0
            and row["pss_bytes"] > 0 and 0 < row["p50_ns"] <= row["p99_ns"]):
        raise ValueError("invalid measurement")
    packets = row["rounds"] * (2 if row["width"] == 1 else 64)
    return (row["bytes"] * 8 / wall, worker / wall, worker / packets / 1000,
            row["generator_ns"] / wall, row["pss_bytes"] / 2**20,
            row["p50_ns"] / 1000, row["p99_ns"] / 1000, 100 * row["max_lane_ns"] / worker)


def report(rows):
    groups = {(case, config): {} for case in CASES for config in CONFIGS}
    for row in rows:
        case = row["width"], row["flows"]
        config = row["queues"], row["pinned"], row["batch"]
        trial = row["trial"]
        if (case, config) not in groups or (row["rounds"], row["bytes"]) != CASES[case][1:]:
            raise ValueError("unexpected queue workload")
        group = groups[case, config]
        if trial not in (1, 2, 3) or trial in group:
            raise ValueError("invalid or repeated trial")
        group[trial] = metrics(row)
    if any(len(group) != 3 for group in groups.values()):
        raise ValueError("incomplete matrix")
    lines = ["# FortisWire queue measurements", "",
             "Each column shows the median of three trials. CPU and proportional memory cover both "
             "endpoints across all queues. Generator CPU is separate. Times cover a complete cycle.", ""]
    for case, (title, _, _) in CASES.items():
        lines.extend([f"## {title}", "",
                      "| Queues | Pinned | Adaptive | Gbit/s | Worker cores | CPU µs/packet | Generator cores | PSS MiB | p50 µs | p99 µs | Busiest pair CPU % |",
                      "|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|"])
        for config in CONFIGS:
            queues, pinned, batch = config
            values = [median(col) for col in zip(*groups[case, config].values())]
            lines.append(f"| {queues} | {'yes' if pinned else 'no'} | {'yes' if batch else 'no'} | "
                         + " | ".join(f"{x:.3f}" for x in values) + " |")
        lines.append("")
    return "\n".join(lines).rstrip()


if __name__ == "__main__":
    print(report(load(Path(sys.argv[1]))))
