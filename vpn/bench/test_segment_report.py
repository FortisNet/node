from pathlib import Path
import unittest

from segment_report import load, report

DATA = Path(__file__).resolve().parents[2] / "docs/benchmarks/udp-live"


class SegmentReport(unittest.TestCase):
    def setUp(self):
        self.rows = load(DATA / "results.csv")

    def test_published_results(self):
        self.assertEqual(report(reversed(self.rows)) + "\n", (DATA / "measurements.md").read_text())

    def test_automatic_mode(self):
        data = DATA.parent / "adaptive"
        rows = load(data / "results.csv")
        self.assertEqual(report(rows) + "\n", (data / "measurements.md").read_text())
        with self.assertRaises(ValueError):
            report(rows[:-1] + self.rows[-1:])

    def test_relative_changes(self):
        for row in self.rows:
            row.update(wall_ns=200000 >> row["segments"], worker_ns=100000 >> row["segments"],
                       max_lane_ns=50000)
        self.assertEqual(report(self.rows).count("+100.0%"), 12)
        self.assertEqual(report(self.rows).count("-50.0%"), 12)

    def test_missing_or_duplicate(self):
        for rows in (self.rows[:-1], self.rows + self.rows[:1]):
            with self.assertRaises(ValueError):
                report(rows)

    def test_invalid_comparisons(self):
        for field in ("pinned", "batch", "flows", "bytes", "rounds", "fixed_size", "trial", "wall_ns"):
            with self.subTest(field=field), self.assertRaises(ValueError):
                report(self.rows[:-1] + [dict(self.rows[-1], **{field: -1})])

    def test_throughput_budget(self):
        from guard_mixed import regressions
        rows = load(DATA.parent / "worker" / "paired.csv")
        for row in rows:
            row["wall_ns"] = 100000000 if row["adaptive"] else 98000000
        self.assertEqual(len(regressions(rows)), 4)
        for row in rows:
            row["wall_ns"] = 100000000 if row["adaptive"] else 99000000
        self.assertEqual(regressions(rows), [])
        for row in rows:
            if row["adaptive"] and row["queues"] == 1 and row["width"] == 32:
                row["wall_ns"] += 1
        self.assertEqual(len(regressions(rows)), 1)
        for bad in (rows[:-1], self.rows):
            with self.assertRaises(ValueError):
                regressions(bad)
