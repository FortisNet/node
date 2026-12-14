import unittest
from itertools import product

from cipher_report import MODES, SIZES, summarize


class CipherReportTest(unittest.TestCase):
    def setUp(self):
        self.rows = []
        for mode, size, trial in product(MODES, SIZES, range(6)):
            volume = 30000 * (size or 564)
            rate = (trial + 1) * (MODES.index(mode) + 1)
            self.rows.append(dict(mode=mode, size=size, trial=trial, packets=30000,
                                  inner_bytes=volume, seconds=volume * 8e-9 / rate, gbps=rate))

    def test_even_medians_by_algorithm_and_size(self):
        results = list(summarize(reversed(self.rows)))
        self.assertEqual(len(results), 7)
        self.assertEqual(results[0], ("mixed", 3.5, 7, 10.5, 3))

    def test_incomplete_or_duplicate(self):
        for rows in (self.rows[1:], self.rows + self.rows[:1]):
            with self.assertRaises(ValueError):
                list(summarize(rows))

    def test_invalid_record(self):
        for field, value in (("mode", "other"), ("trial", 6), ("size", 10),
                             ("gbps", "nan"), ("gbps", 9), ("seconds", "inf"),
                             ("seconds", 0), ("packets", 1), ("inner_bytes", 0)):
            with self.subTest(field=field), self.assertRaises(ValueError):
                list(summarize([dict(self.rows[0], **{field: value})] + self.rows[1:]))
