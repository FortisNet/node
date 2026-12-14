import unittest

from memory_report import summarize


class MemoryReportTest(unittest.TestCase):
    def setUp(self):
        self.names = ("before", "after")
        self.rows = [
            dict(build=name, trial=trial, server_stack_kib=76 if name == "before" else 28,
                 client_stack_kib=28, pair_p50_ns=1000 * trial, pair_p99_ns=6500,
                 workers_cpu_us=1500)
            for trial in range(1, 7)
            for name in (self.names if trial % 2 else reversed(self.names))
        ]

    def test_medians_and_units(self):
        self.assertEqual(list(summarize(self.rows, self.names)),
                         [("before", 76, 28, 3.5, 6.5, 1.5), ("after", 28, 28, 3.5, 6.5, 1.5)])

    def test_incomplete_duplicate_or_wrong_order(self):
        for rows in (self.rows[:-1], self.rows + self.rows[:1], self.rows[::-1]):
            with self.assertRaises(ValueError):
                list(summarize(rows, self.names))

    def test_bad_measurement(self):
        for key in ("server_stack_kib", "client_stack_kib", "workers_cpu_us", "pair_p50_ns", "pair_p99_ns"):
            with self.subTest(key=key), self.assertRaises(ValueError):
                list(summarize([dict(self.rows[0], **{key: 0})] + self.rows[1:], self.names))
        self.rows[0]["pair_p99_ns"] = 1
        with self.assertRaises(ValueError):
            list(summarize(self.rows, self.names))


if __name__ == "__main__":
    unittest.main()
