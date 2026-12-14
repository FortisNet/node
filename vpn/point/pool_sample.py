"""Measure only the daemon tree inside the isolated two-client namespace."""
import os
from pathlib import Path
import statistics
import time

from linux_check import check


def daemon_pss():
    values = {}
    for name in Path("/proc").glob("[0-9]*/comm"):
        if name.read_text().strip() != "fortiswired":
            continue
        lines = (name.parent / "smaps_rollup").read_text().splitlines()
        values[name.parent] = int(next(line for line in lines if line.startswith("Pss:")).split()[1])
    return values


if __name__ == "__main__":
    check(os.getenv("FORTIS_DISPOSABLE_LAB") == "yes", "lab only")
    shared = os.getenv("FW_SHARED_GATEWAY") == "yes"
    baseline = daemon_pss()
    check(len(baseline) == (2 if shared else 5), "unexpected daemon count")
    samples = []
    for _ in range(5):
        time.sleep(.5)
        values = daemon_pss()
        check(values.keys() == baseline.keys(), "daemon changed")
        samples.append(sum(values.values()))
    print("shared" if shared else "dedicated", len(baseline), *samples, statistics.median(samples), sep=",")
