"""Regenerate the paper's numerical exhibits from the archived experiment."""
import csv
import hashlib
import math
import statistics
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE / "evidence" if (HERE / "evidence").is_dir() else HERE.parent
sys.path.insert(0, str(ROOT / "vpn/bench"))
from compare_report import summarize, validate  # noqa: E402

DATA = ROOT / "docs/benchmarks/aegis-memory"
LABELS = {
    ("burst", 0, 64): "Mixed, 64",
    ("burst", 0, 16): "Mixed, 16",
    ("burst", 64, 64): "64 B, 64",
    ("burst", 1400, 64): "1,400 B, 64",
    ("paced", 0, 16): "Paced, 16",
    ("trains", 0, 64): "Trains, 64",
    ("rtt", 64, 1): "64 B, RTT",
}


def check(condition, message):
    if not condition:
        raise ValueError(message)


def read(name):
    with (DATA / name).open(newline="") as stream:
        return list(csv.DictReader(stream))


def accounting(row):
    """Return inner packets per data record for this exact no-padding experiment."""
    n, inner, outer, size = (int(row[k]) for k in
                             ("packets", "inner_bytes", "lo_tx_bytes", "inner_size"))
    if row["mode"] == "fortiswire":
        records, remainder = divmod(outer - inner - 2*n, 53)
        check(remainder == 0 and 0 < records <= n <= 4*records, "impossible record count")
        if size:
            check(min(4, (1435-4)//(size+2))*records >= n, "capacity exceeded")
        return n / records
    sizes = [size] if size else [64, 128, 256, 512, 1024, 1400]
    q, r = divmod(n, len(sizes))
    extra = [60 + (-length) % 16 for length in sizes]
    check(outer == inner + q*sum(extra) + sum(extra[:r]), "unexpected WireGuard overhead")
    return 1.


def generate():
    raw = read("raw.csv")
    summary = [{k: str(v) for k, v in row.items()} for row in summarize(raw)]
    check(summary == read("median.csv") and len(raw) == 42, "archive mismatch")
    observations = {}
    for row in raw:
        (mode, case), trial, values = validate(row)
        values["occupancy"] = accounting(row)
        observations[mode, case, trial] = values
    memory = read("memory.csv")
    def identity(row):
        return (row["mode"], (row["case"], int(row["inner_size"]), int(row["width"])), int(row["trial"]))
    check(len(memory) == 42 and {identity(r) for r in memory} == set(observations), "memory coverage")
    for row in memory:
        for field in ("file_bytes", "anon_bytes", "kernel_bytes"):
            observations[identity(row)][field] = int(row[field])/2**20
    factors, variation, effects = [], [], []
    results, costs, packing, plot = [], [], [], []
    for index, (case, name) in enumerate(LABELS.items()):
        def series(field, mode):
            return [observations[mode, case, i][field] for i in (1, 2, 3)]
        def pair(field):
            return [statistics.median(series(field, m)) for m in ("fortiswire", "wireguard")]
        def fmt(field, digits):
            return " & ".join(f"{v:.{digits}f}" for v in pair(field))
        a, b = pair("gbps")
        def reduction(field, base=0):
            fw, wg = pair(field)
            return f"{100*(wg-fw)/(wg+base):.1f}\\%"
        comparable = case[0] in ("burst", "trains")
        cpu_effect = reduction("net_cores") if comparable else "---"
        rate = f"{a/b:.2f}$\\times$" if case[0] == "burst" else "---"
        fw_mem, wg_mem = pair("delta_mib")
        effects.append(" & ".join([name, rate, reduction("p50_us"), reduction("p99_us"),
                                  cpu_effect, reduction("lo_extra_pct", 100), f"+{fw_mem-wg_mem:.2f}"]))
        results.append(f"{name} & {fmt('gbps',3)} & {fmt('p50_us',1)} & {fmt('p99_us',1)}")
        cpu = fmt("net_cores",3) if case[0] in ("burst", "trains") else "--- & ---"
        costs.append(f"{name} & {cpu} & {fmt('delta_mib',2)} & {fmt('lo_extra_pct',2)}")
        if index < 4:
            f, w = series("gbps","fortiswire"), series("gbps","wireguard")
            ratios = [x/y for x, y in zip(f, w)]
            speed = statistics.geometric_mean(ratios)
            wire = statistics.geometric_mean(
                (100+y)/(100+x) for x, y in zip(series("lo_extra_pct", "fortiswire"),
                                                 series("lo_extra_pct", "wireguard")))
            saved = 100 * (1 - 1/pair("occupancy")[0])
            factors.append(f"{name} & {saved:.1f}\\% & {wire:.3f} & {speed/wire:.3f} & {speed:.3f}")
            logs = [math.log(x) for x in ratios]
            variation.append(name + " & " + " & ".join(f"{x:.3f}" for x in ratios)
                             + f" & {statistics.stdev(logs):.3f} & {min(f)/max(w):.3f}")
            args = [name, str(3-index), *(f"{v:.6f}" for v in [*sorted(f), *sorted(w)]), f"{a/b:.2f}"]
            plot.append(r"\trialrow" + "".join("{"+v+"}" for v in args))
            occupancy = pair("occupancy")[0]
            packing.append(f"{name} & {occupancy:.3f} & {2+53/occupancy:.2f} & {fmt('net_cores_per_gbps',3)}")
        if index == 0:
            print("Mixed × 64 component medians in MiB", {k:pair(k) for k in ("anon_bytes","file_bytes","kernel_bytes")})
        print(name, "Gb/s", pair("gbps"), "p99", pair("p99_us"), "occupancy", pair("occupancy")[0])
    lines = ["% Generated by analyse.py from the pinned raw data."]
    for macro, rows in (("timings", results), ("resources", costs), ("packing", packing),
                        ("factors", factors), ("variation", variation), ("effects", effects)):
        lines += ["\\newcommand{\\" + macro + "}{%", *(r + r" \\" for r in rows), "}"]
    lines += [r"\newcommand{\trialplot}{%", *plot, "}"]
    for f in ("raw.csv","memory.csv","median.csv"):
        lines.append("% " + f + " SHA-256 " + hashlib.sha256((DATA / f).read_bytes()).hexdigest())
    return "\n".join(lines)+"\n"


if __name__ == "__main__":
    text = generate()
    target = HERE / "measurements.tex"
    if sys.argv[1:] == ["--check"]:
        check(target.read_text() == text, "regenerate measurements.tex")
    elif not sys.argv[1:]:
        target.write_text(text)
    else:
        raise SystemExit("usage: python3 -B analyse.py [--check]")
