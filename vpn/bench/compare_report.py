"""Validate and summarise the matched Linux tunnel matrix using only the standard library."""
import csv
import math
import statistics
import sys
from collections import defaultdict

MODES = ("wireguard", "balanced", "aes128", "chacha")
CURRENT = ("wireguard", "fortiswire")
CASES = (("rtt", 64, 1), ("burst", 0, 64), ("burst", 0, 16), ("burst", 64, 64),
         ("burst", 1400, 64), ("paced", 0, 16), ("trains", 0, 64))
MIX = (64, 128, 256, 512, 1024, 1400)
MIB = 1024**2


def validate(row):
    mode, trial = row["mode"], int(row["trial"])
    case = (row["case"], int(row["inner_size"]), int(row["width"]))
    kind, size, width = case
    if mode not in MODES + CURRENT or trial not in (1, 2, 3) or case not in CASES:
        raise ValueError(f"Unexpected case {mode} {trial} {case}")
    values = {k: float(v) for k, v in row.items() if k not in ("case", "mode")}
    if not all(math.isfinite(x) for x in values.values()):
        raise ValueError("Non-finite measurement")
    n = int(row["packets"])
    if n <= 0 or n % (2 if kind == "rtt" else width):
        raise ValueError("Partial cycle")
    expected = size*n if size else n//6 * sum(MIX) + sum(MIX[:n % 6])
    if expected != int(row["inner_bytes"]):
        raise ValueError("Inner byte count inconsistent with packet schedule")
    t = values["seconds"]
    if t < (4 if kind == "paced" else 1.5) or not math.isclose(
            expected*8e-9/t, values["gbps"], abs_tol=0.000002):
        raise ValueError("Rate or duration mismatch")
    if kind == "trains" and n != 98304:
        raise ValueError("Incomplete fixed train")
    if kind in ("paced", "trains") and abs(values["gbps"] - 0.1) > 0.001:
        raise ValueError("Missed fixed-rate target by more than 1%")
    if not 0 < values["p50_us"] <= values["p95_us"] <= values["p99_us"]:
        raise ValueError("Invalid latency quantiles")
    values["net_cores"] = values["vm_cores"] - values["idle_cores"]
    if not math.isclose(values["net_cores_per_gbps"] * values["gbps"],
                        values["net_cores"], abs_tol=0.0001):
        raise ValueError("CPU rate mismatch")
    if "lo_tx_bytes" in row:
        tx = int(row["lo_tx_bytes"])
        if tx <= expected:
            raise ValueError("Invalid loopback byte count")
        values["lo_extra_pct"] = 100 * (tx - expected) / expected
    values["pps"] = n/t
    values["container_mib"] = values["cgroup_after"]/MIB
    values["delta_mib"] = (values["cgroup_after"]-values["cgroup_before"])/MIB
    values["rss_delta_mib"] = (values["rss_after"]-values["rss_before"])/MIB
    values["vm_delta_mib"] = (values["available_before"]-values["available_after"])/MIB
    return (mode, case), trial, values


def summarize(rows):
    groups = defaultdict(dict)
    counters = None
    for row in rows:
        if counters is None:
            counters = "lo_tx_bytes" in row
        if counters != ("lo_tx_bytes" in row):
            raise ValueError("Inconsistent loopback counters")
        key, trial, values = validate(row)
        if trial in groups[key]:
            raise ValueError(f"Duplicate {key} trial {trial}")
        groups[key][trial] = values
    fields = ("gbps", "pps", "vm_cores", "net_cores", "net_cores_per_gbps", "process_cores",
              "p50_us", "p95_us", "p99_us", "container_mib", "delta_mib", "rss_delta_mib", "vm_delta_mib")
    if counters:
        fields += ("lo_extra_pct",)
    modes = CURRENT if any(mode == "fortiswire" for mode, _ in groups) else MODES
    if any(mode not in modes for mode, _ in groups):
        raise ValueError("Mixed executable and legacy trials")
    for case in CASES:
        for mode in modes:
            group = groups[mode, case]
            if set(group) != {1, 2, 3}:
                raise ValueError(f"Incomplete {mode} {case}")
            result = dict(mode=mode, case=case[0], size=case[1] or "mixed", width=case[2])
            for field in fields:
                samples = [r[field] for r in group.values()]
                result[field] = round(statistics.median(samples), 6)
                if field in ("gbps", "net_cores", "p99_us", "delta_mib"):
                    result[field+"_min"] = round(min(samples), 6)
                    result[field+"_max"] = round(max(samples), 6)
            yield result


if __name__ == "__main__":
    data = list(summarize(csv.DictReader(sys.stdin)))
    writer = csv.DictWriter(sys.stdout, fieldnames=data[0], lineterminator="\n")
    writer.writeheader()
    writer.writerows(data)
