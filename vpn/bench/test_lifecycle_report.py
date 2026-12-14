from pathlib import Path
import unittest
from lifecycle_report import load, report


class LifecycleReport(unittest.TestCase):
    def setUp(self):
        root = Path(__file__).resolve().parents[2] / "docs/benchmarks/lifecycle"
        self.churn = load(root / "churn.csv")
        self.dispatch = load(root / "dispatch.csv")

    def test_cpu_units_and_direction(self):
        for row in self.dispatch:
            us = 2 if row["mode"] == "poll" else 3
            row["receive_cpu_ns"] = us * 1000 * row["active"] * row["rounds"]
        self.assertEqual(report(self.churn, self.dispatch).count("2.000 | 3.000 | +50.0%"), 4)

    def test_incomplete_run(self):
        with self.assertRaises(ValueError):
            report(self.churn, self.dispatch[:-1])
        with self.assertRaises(ValueError):
            report(self.churn[:-1], self.dispatch)

    def test_leaked_fd(self):
        self.churn[2]["final_fds"] += 1
        with self.assertRaises(ValueError):
            report(self.churn, self.dispatch)


if __name__ == "__main__":
    unittest.main()
