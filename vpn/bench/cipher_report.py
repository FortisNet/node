"""Summarize complete crypto --record runs. Rates count each payload once."""
import csv
import math
import statistics
import sys
from itertools import product
from pathlib import Path

MODES = ("id-aes128-GCM", "id-aes256-GCM", "ChaCha20-Poly1305")
SIZES = (0, 64, 128, 256, 512, 1024, 1400)


def summarize(rows):
    remaining = set(product(MODES, SIZES, range(6)))
    rates = {(m, n): [] for m, n in product(MODES, SIZES)}
    for row in rows:
        mode, size, trial = row["mode"], int(row["size"]), int(row["trial"])
        key = mode, size, trial
        if key not in remaining:
            raise ValueError(f"duplicate or unexpected trial {key}")
        remaining.remove(key)
        seconds, rate = float(row["seconds"]), float(row["gbps"])
        volume = 30000 * (size or 564)
        if (int(row["packets"]) != 30000 or int(row["inner_bytes"]) != volume
                or not math.isfinite(seconds) or seconds <= 0 or rate <= 0
                or not math.isclose(rate, volume * 8e-9 / seconds, rel_tol=1e-5, abs_tol=1e-6)):
            raise ValueError(f"inconsistent measurements {key}")
        rates[mode, size].append(rate)
    if remaining:
        raise ValueError(f"missing {len(remaining)} trials")
    for size in SIZES:
        aes, aes256, chacha = (statistics.median(rates[m, size]) for m in MODES)
        yield size or "mixed", aes, aes256, chacha, chacha / aes


if __name__ == "__main__":
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["run", "bytes", "aes128_gbps", "aes256_gbps", "chacha_gbps", "chacha_over_aes128"])
    for name in sys.argv[1:]:
        with open(name, newline="") as source:
            for size, *values in summarize(csv.DictReader(source)):
                writer.writerow([Path(name).stem, size, *(f"{v:.4f}" for v in values)])
