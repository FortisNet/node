"""Gate automatic processing against the same executable's batch-only control."""
from pathlib import Path
from statistics import median
import sys

from segment_report import load, report


def regressions(rows):
    rows = list(rows)
    report(rows)  # Reject mixed versions, missing trials or invalid measurements.
    if "adaptive" not in rows[0]:
        raise ValueError("automatic processing trials required")
    failures = []
    for queues in (1, 2):
        for width, label in ((64, "mixed"), (32, "duplex")):
            # All samples of this case transfer exactly the same byte count.
            # Comparing median wall times avoids rounding the throughput ratio.
            control, candidate = (
                median(row["wall_ns"] for row in rows if row["queues"] == queues and
                       row["width"] == width and row["fixed_size"] == 0 and row["adaptive"] == mode)
                for mode in (0, 1))
            if control * 100 < candidate * 99:
                failures.append(f"{queues} queue(s), {label}, {100 * (control / candidate - 1):+.2f}%")
    return failures


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 guard_mixed.py paired.csv")
    failures = regressions(load(Path(sys.argv[1])))
    if failures:
        print("Mixed throughput fell more than 1% compared with batching alone", file=sys.stderr)
        sys.exit("\n".join(failures))
    print("Mixed throughput within budget")
