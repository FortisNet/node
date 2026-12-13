"""Validate paired encrypted UDP trials and compare medians."""
from pathlib import Path
from statistics import median
import sys

from queue_report import load, metrics

CASES = {
    (64, 0): ("Mixed", 1536, 55443456),
    (64, 64): ("64 B", 1536, 6291456),
    (64, 512): ("512 B", 1536, 50331648),
    (64, 1400): ("1400 B", 1536, 137625600),
    (32, 0): ("Duplex", 1536, 55443456),
    (1, 0): ("Ping-pong", 4096, 4619928),
}


def report(rows):
    rows = list(rows)
    fields = {name for row in rows for name in ("adaptive", "segments") if name in row}
    if len(fields) != 1:
        raise ValueError("missing or ambiguous processing mode")
    mode_field = fields.pop()
    groups = {(q, case, mode): {} for q in (1, 2) for case in CASES for mode in (0, 1)}
    for row in rows:
        case = row["width"], row["fixed_size"]
        key = row["queues"], case, row.get(mode_field)
        if (key not in groups or row["flows"] != row["width"] or row["batch"] != 1
                or row["pinned"] or (row["rounds"], row["bytes"]) != CASES[case][1:]):
            raise ValueError("incompatible workload")
        trial = row["trial"]
        if trial not in (1, 2, 3) or trial in groups[key]:
            raise ValueError("invalid or repeated trial")
        groups[key][trial] = metrics(row)
    if any(len(group) != 3 for group in groups.values()):
        raise ValueError("incomplete matrix")
    lines = ["# Encrypted UDP measurements", "",
             f"Each pair shows the three-trial median for batch / {mode_field}. Changes compare medians.", "",
             "| Queues | Traffic | Gbit/s | Change | Worker cores | CPU µs/packet | CPU change/packet | PSS MiB | p50 µs | p99 µs |",
             "|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|"]
    for q in (1, 2):
        for case, (label, _, _) in CASES.items():
            a, b = ([median(col) for col in zip(*groups[q, case, m].values())] for m in (0, 1))
            cells = [str(q), label]
            for i in (0, 1, 2, 4, 5, 6):
                cells.append(f"{a[i]:.3f} / {b[i]:.3f}")
                if i in (0, 2):
                    cells.append(f"{100 * (b[i] / a[i] - 1):+.1f}%")
            lines.append("| " + " | ".join(cells) + " |")
    return "\n".join(lines)


if __name__ == "__main__":
    print(report(load(Path(sys.argv[1]))))
