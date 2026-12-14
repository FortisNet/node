import unittest
from queue_report import CASES, CONFIGS, metrics, report


class QueueReport(unittest.TestCase):
    def setUp(self):
        self.rows = [
            dict(trial=t, queues=q, pinned=p, batch=b, width=w, flows=f, rounds=n, bytes=size,
                 wall_ns=100000000, worker_ns=8192000, generator_ns=10000000,
                 pss_bytes=10485760, p50_ns=2000, p99_ns=4000, max_lane_ns=8192000)
            for (w, f), (_, n, size) in CASES.items()
            for q, p, b in CONFIGS for t in (1, 2, 3)
        ]

    def test_units(self):
        self.assertEqual(metrics(self.rows[0]), (0.36972672, 0.08192, 1, 0.1, 10, 2, 4, 100))
        self.assertAlmostEqual(metrics(self.rows[-1])[2], 1 / 12)
        self.assertEqual(report(self.rows).count("10.000 |"), 48)

    def test_incomplete_or_incompatible(self):
        with self.assertRaises(ValueError):
            report(self.rows[:-1])
        with self.assertRaises(ValueError):
            report(self.rows + self.rows[:1])
        self.rows[-1]["bytes"] -= 1
        with self.assertRaises(ValueError):
            report(self.rows)

    def test_bad_timing(self):
        self.rows[0]["p99_ns"] = 1
        with self.assertRaises(ValueError):
            report(self.rows)


if __name__ == "__main__":
    unittest.main()
