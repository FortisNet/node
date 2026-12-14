"""Summarise trials without treating unlike paths as equivalent."""
from collections import defaultdict
import csv
import math
from pathlib import Path
from statistics import median
import sys

root = Path(sys.argv[1])
writer = csv.writer(sys.stdout, lineterminator="\n")
fields = ("gbps", "pps", "cpu_cores_per_gbps", "p50_ns", "p95_ns", "p99_ns", "p999_ns",
          "peak_rss_kib", "cpu_cores", "outer_per_inner")
writer.writerow(["source", "mode", "inner_size", *fields])
for path in sorted(root.glob("*.csv")):
    groups = defaultdict(list)
    with path.open() as stream:
        records = csv.DictReader(stream)
        if "cpu_cores_per_gbps" not in records.fieldnames:
            continue
        for r in records:
            if r["mode"] == "mode":
                continue
            key = (r["mode"], int(r["size"]))
            row = {k: float(v) for k, v in r.items() if k != "mode"}
            if not all(math.isfinite(v) and v >= 0 for v in row.values()):
                raise ValueError((path, key, row))
            if not row["p50_ns"] <= row["p95_ns"] <= row["p99_ns"] <= row["p999_ns"]:
                raise ValueError((path, key, "unordered quantiles"))
            if not math.isclose(row["inner_bytes"] * 8e-9 / row["seconds"], row["gbps"], rel_tol=0.0001):
                raise ValueError((path, key, "invalid throughput"))
            row["cpu_cores"] = row["cpu_seconds"] / row["seconds"]
            row["outer_per_inner"] = row["outer_ip_bytes"] / row["inner_bytes"]
            groups[key].append(row)
    for (mode, size), trials in sorted(groups.items()):
        if sorted(r["trial"] for r in trials) != [0, 1, 2]:
            raise ValueError((path, mode, size, "missing trial"))
        if len({(r["packets"], r["inner_bytes"], r["outer_ip_bytes"]) for r in trials}) != 1:
            raise ValueError((path, mode, size, "inconsistent trials"))
        writer.writerow([path.name, mode, size or "mixed",
                         *[round(median(r[k] for r in trials), 6) for k in fields]])
