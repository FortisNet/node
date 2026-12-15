"""Check the four-treatment crossover and generate its table and paired plot."""
import csv
import math
import sys
from pathlib import Path
from statistics import median, geometric_mean

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from analyse import check

MODES = ("aes1", "aes4", "aegis1", "aegis4")
ORDER = ("0132", "1203", "2310", "3021")
MIX = (64, 128, 256, 512, 1024, 1400)


def generate(rows):
    check(len(rows) == 16, "expected 16 measurements")
    runs = {}
    for pos, row in enumerate(rows):
        block, col = divmod(pos, 4)
        mode = row["mode"]
        check(mode == MODES[int(ORDER[block][col])] and int(row["trial"]) == block+1, "order")
        check((row["case"], row["inner_size"], row["width"]) == ("burst", "0", "64"), "case")
        v = {k: float(x) for k, x in row.items() if k not in ("mode", "case")}
        check(all(map(math.isfinite, v.values())), "nonfinite")
        n, b, outer = (int(row[k]) for k in ("packets", "inner_bytes", "lo_tx_bytes"))
        q, r = divmod(n, len(MIX))
        check(n > 0 and n % 64 == 0 and b == q*sum(MIX)+sum(MIX[:r]), "inner bytes")
        check(v["seconds"] >= 1.5 and abs(v["gbps"]-8e-9*b/v["seconds"]) < 0.000002, "rate")
        check(0 < v["p50_us"] <= v["p95_us"] <= v["p99_us"], "quantiles")
        check(abs(v["net_cores_per_gbps"]*v["gbps"]-v["vm_cores"]+v["idle_cores"]) < .0001, "cpu")
        records, rem = divmod(outer-b-2*n, 53 if mode.startswith("aegis") else 69)
        check(rem == 0 and 0 < records <= n <= int(mode[-1])*records, "framing")
        v["occupancy"] = n/records
        runs[mode, block] = v

    lines = [r"\newcommand{\profiletable}{%"]
    for mode, label in zip(MODES, ("DTLS AES-GCM, 1", "DTLS AES-GCM, 4", "Direct AEGIS, 1", "Direct AEGIS, 4")):
        def values(field):
            return [runs[mode, i][field] for i in range(4)]
        g = values("gbps")
        lines.append(f"{label} & {min(g):.3f} & {median(g):.3f} & {max(g):.3f} & "
                     f"{median(values('p99_us')):.1f} & {median(values('net_cores_per_gbps')):.3f} & "
                     f"{median(values('occupancy')):.3f}" + r" \\")
    lines.extend(["}", r"\newcommand{\profileplot}{%"])
    def rate(mode, block):
        return runs[mode, block]["gbps"]
    gains = {}
    for name in ("aes", "aegis"):
        gains[name] = [rate(name+"4", i)/rate(name+"1", i) for i in range(4)]
    for i in range(4):
        a, g = gains["aes"][i], gains["aegis"][i]
        lines.append(r"\gainpair" + f"{{{i+1}}}{{{a:.6f}}}{{{g:.6f}}}")
    lines.append("}")
    a, g = [geometric_mean(arr) for arr in gains.values()]
    for name, val in (("dtlsgain", a), ("directgain", g), ("interaction", g/a)):
        lines.append(r"\newcommand{" + chr(92) + name + "}{" + f"{val:.3f}" + "}")
    return "\n".join(lines)+"\n"


if __name__ == "__main__":
    with (HERE / "factorial.csv").open() as f:
        print(generate(list(csv.DictReader(f))), end="")
