"""Protect benchmark comparisons against partial or inconsistent measurements."""
import csv
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "vpn/bench"))
from compare_report import summarize  # noqa: E402


class ReportTest(unittest.TestCase):
    def setUp(self):
        with (ROOT / "docs/benchmarks/matched/raw.csv").open() as data:
            self.rows = list(csv.DictReader(data))

    def test_complete(self):
        report = list(summarize(self.rows))
        self.assertEqual(len(report), 28)
        row = next(r for r in report if r["mode"] == "wireguard" and r["case"] == "trains")
        self.assertAlmostEqual(row["gbps"], .1, places=3)
        self.assertTrue(row["p50_us"] <= row["p95_us"] <= row["p99_us"])

    def test_worker_matrix(self):
        rows = [{**r, "mode": "fortiswire" if r["mode"] == "balanced" else r["mode"]}
                for r in self.rows if r["mode"] in ("wireguard", "balanced")]
        self.assertEqual(len(list(summarize(rows))), 14)
        with self.assertRaisesRegex(ValueError, "Mixed"):
            list(summarize(rows + [next(r for r in self.rows if r["mode"] == "aes128")]))

    def test_aegis_results_match_raw_trials(self):
        for run in ("aegis-wireguard", "aegis-memory"):
            directory = ROOT / "docs/benchmarks" / run
            with (directory / "raw.csv").open() as raw, (directory / "median.csv").open() as medians:
                results = list(summarize(csv.DictReader(raw)))
                self.assertEqual(len(results), 14)
                self.assertEqual([{k: str(v) for k, v in row.items()} for row in results],
                                 list(csv.DictReader(medians)))

    def test_incomplete(self):
        with self.assertRaisesRegex(ValueError, "Incomplete"):
            list(summarize(self.rows[:-1]))
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            list(summarize(self.rows + [self.rows[0]]))

    def test_optional_loopback_counters(self):
        rows = [dict(r, lo_tx_bytes=str(int(r["inner_bytes"])*2)) for r in self.rows]
        self.assertTrue(all(r["lo_extra_pct"] == 100 for r in summarize(rows)))
        with self.assertRaisesRegex(ValueError, "Inconsistent loopback"):
            list(summarize([self.rows[0], *rows[1:]]))
        with self.assertRaisesRegex(ValueError, "Invalid loopback"):
            list(summarize([dict(rows[0], lo_tx_bytes="0"), *rows[1:]]))

    def test_corrupt_measurements(self):
        for key, value in (("inner_bytes", "10"), ("gbps", "0.5"), ("packets", "11"),
                           ("seconds", "nan"), ("p50_us", "999999"), ("net_cores_per_gbps", "9999")):
            with self.subTest(field=key), self.assertRaises(ValueError):
                list(summarize([{**self.rows[0], key: value}, *self.rows[1:]]))


if __name__ == "__main__":
    unittest.main()
