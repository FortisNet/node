"""Offline, deterministic, session-separated two-class leak check on synthetic traces."""
import csv
import json
import statistics
import sys

rows = list(csv.DictReader(sys.stdin))
summary = {}
for profile in ("single", "bucket"):
    subset = [r for r in rows if r["profile"] == profile]
    train = [r for r in subset if int(r["session"]) < 32]
    test = [r for r in subset if int(r["session"]) >= 32]
    assert len(train) == len(test) == 2048
    result = {"setup_median_ns": statistics.median(int(r["setup_ns"]) for r in subset),
              "outer_bytes_per_inner": sum(int(r["udp_payload"]) + 28 for r in subset) /
                                       sum(int(r["inner"]) for r in subset)}
    for field in ("udp_payload", "elapsed_ns", "record_type"):
        centers = [statistics.median(int(r[field]) for r in train if int(r["inner"]) == size)
                   for size in (64, 96)]
        counts = [0, 0, 0, 0]
        for r in test:
            x = int(r[field])
            predicted = abs(x - centers[1]) < abs(x - centers[0])
            counts[2 * (int(r["inner"]) == 96) + predicted] += 1
        tn, fp, fn, tp = counts
        result[field] = dict(centers=centers, fp_rate=fp/(tn+fp), fn_rate=fn/(fn+tp),
                             accuracy=(tn+tp)/len(test), confusion=counts)
    summary[profile] = result
print(json.dumps(summary, indent=2))
