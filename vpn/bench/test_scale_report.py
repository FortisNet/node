import unittest

from scale_report import metrics, summary, MODES, SIZES


def sample(n=100, mode="library"):
    return dict(mode=mode, peers=n, rounds=16, packet_bytes=256, setup_us=1000000,
                wall_us=16000, server_cpu_us=8000, p50_ns=5500, p99_ns=7900,
                base_rss=4096, idle_rss=4096+n*1024, active_rss=4096+n*2048,
                base_heap=500, idle_heap=500+n*4096, active_heap=500+n*8192,
                base_kernel=1000, idle_kernel=2000, active_kernel=1000+2**20)


class ScaleReport(unittest.TestCase):
    def test_counts_both_directions_and_subtracts_overhead(self):
        self.assertEqual(metrics(sample()), (1, 2, 4, 8, 1, 1, 0.4096, 0.5, 2.5, 5.5, 7.9))

    def test_partial_or_incompatible_results_fail(self):
        rows = [sample(n, mode) for n in SIZES for mode in MODES for _ in range(3)]
        rows[0]["p99_ns"] *= 10
        self.assertEqual(summary(rows).count("7.900"), 6)
        with self.assertRaises(ValueError):
            summary(rows[:-1])
        rows[-1]["packet_bytes"] = 128
        with self.assertRaises(ValueError):
            summary(rows)


if __name__ == "__main__":
    unittest.main()
