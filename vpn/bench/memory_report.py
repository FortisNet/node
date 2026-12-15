"""Extract measured cgroup components, matching each trial to its own pre-setup baseline."""
import csv
import sys

from compare_report import CASES, CURRENT


def extract(lines):
    samples = {}
    base = None
    group = None
    for line in lines:
        if not line.startswith("memory,"):
            continue
        _, mode, trial, kind, size, width, anon, file, kernel = line.strip().split(",")
        owner = mode, int(trial)
        values = int(anon), int(file), int(kernel)
        if mode not in CURRENT or owner[1] not in (1, 2, 3) or min(values) < 0:
            raise ValueError("Invalid memory sample")
        if kind == "base":
            if group:
                raise ValueError("Incomplete memory group")
            base = owner, values
            group = None
            continue
        case = (kind, int(size), int(width))
        if not base or base[0] != owner or case not in CASES or (owner, case) in samples:
            raise ValueError("Missing baseline, duplicate or unknown sample")
        if group is None:
            group = next(set(g) for g in (CASES[:3] + (CASES[5],), CASES[3:5], CASES[6:]) if case in g)
        if case not in group:
            raise ValueError("Mixed memory groups")
        group.remove(case)
        samples[owner, case] = tuple(a - b for a, b in zip(values, base[1]))
        if not group:
            base = None
    if base or len(samples) != len(CASES) * len(CURRENT) * 3:
        raise ValueError("Incomplete memory data")
    return samples


if __name__ == "__main__":
    rows = extract(sys.stdin)
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(("mode", "trial", "case", "inner_size", "width", "anon_bytes", "file_bytes", "kernel_bytes"))
    for (owner, case), delta in rows.items():
        writer.writerow((*owner, *case, *delta))
