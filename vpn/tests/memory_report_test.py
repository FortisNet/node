import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bench"))
from memory_report import extract
from compare_report import CURRENT


class MemoryReportTest(unittest.TestCase):
    def setUp(self):
        self.lines = []
        for mode in CURRENT:
            for trial in (1, 2, 3):
                prefix = f"memory,{mode},{trial},"
                for cases in (["rtt,64,1", "burst,0,64", "burst,0,16", "paced,0,16"],
                              ["burst,64,64", "burst,1400,64"], ["trains,0,64"]):
                    self.lines.append(prefix + "base,0,0,10,20,30")
                    self.lines.extend(prefix + case + ",18,18,30" for case in cases)

    def test_deltas(self):
        samples = extract(self.lines)
        self.assertEqual(len(samples), 42)
        self.assertEqual(set(samples.values()), {(8, -2, 0)})

    def test_missing_and_duplicate_samples(self):
        for lines in (self.lines[1:], self.lines[:-1], self.lines + self.lines,
                      self.lines[:5] + self.lines[6:]):
            with self.assertRaises(ValueError):
                extract(lines)


if __name__ == "__main__":
    unittest.main()
