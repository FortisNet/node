"""Summarise only complete, like-for-like runs of the scale benchmark."""
import csv
import sys
from statistics import median

SIZES = (100, 1000, 10000)
MODES = ("library", "compact")


def metrics(row):
    v = {key: int(value) for key, value in row.items() if key != "mode"}
    if (v["packet_bytes"], v["rounds"]) != (256, 16):
        raise ValueError("unexpected workload")
    if not 0 < v["p50_ns"] <= v["p99_ns"] or min(v.values()) <= 0:
        raise ValueError("invalid sample")
    peers = v["peers"]
    packets = 2 * peers * v["rounds"]
    return (
        *((v[phase + "_" + field] - v["base_" + field]) / peers / 1024
          for field in ("rss", "heap") for phase in ("idle", "active")),
        (v["active_kernel"] - v["base_kernel"]) / 2**20,
        v["setup_us"] / 1e6,
        packets * v["packet_bytes"] * 8 / v["wall_us"] / 1000,
        v["server_cpu_us"] / v["wall_us"],
        v["server_cpu_us"] / packets,
        v["p50_ns"] / 1000,
        v["p99_ns"] / 1000,
    )


def summary(rows):
    groups = {(n, mode): [] for n in SIZES for mode in MODES}
    for row in rows:
        key = int(row["peers"]), row["mode"]
        if key not in groups:
            raise ValueError("unexpected group")
        groups[key].append(metrics(row))
    if any(len(group) != 3 for group in groups.values()):
        raise ValueError("expected three runs per group")
    lines = [
        "# Server scale results",
        "",
        "Medians of three processes per mode and size. Memory columns show growth from the warm baseline. "
        "RSS and heap are KiB per server peer. Kernel is MiB for both processes combined.",
        "",
        "| Peers | Mode | Idle RSS | Active RSS | Idle heap | Active heap | Kernel | Setup s | Gbit/s | Server cores | CPU µs/packet | RTT p50 µs | RTT p99 µs |",
        "|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for (n, mode), group in groups.items():
        values = " | ".join(f"{median(col):.3f}" for col in zip(*group))
        lines.append(f"| {n:,} | {mode} | {values} |")
    return "\n".join(lines)


if __name__ == "__main__":
    with open(sys.argv[1], newline="") as data:
        print(summary(csv.DictReader(data)))
