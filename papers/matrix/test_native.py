"""Regression checks for the native VM measurement gate."""
import csv
import tempfile
import unittest
from pathlib import Path

import native


class NativeResults(unittest.TestCase):
    def test_rejects_invalid_observations(self):
        source = Path(__file__).with_name('native.csv')
        with source.open() as stream:
            rows = list(csv.DictReader(stream))
        native.check_paper(native.read(source))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/'changed.csv'
            for key, bad in [('mode','wireguard'), ('trial','3'), ('p50_us','nan'),
                             ('p99_us','0'), ('packets','1'), ('inner_bytes','512'),
                             ('lo_tx_bytes','0'), ('seconds','0.5'), ('gbps','1'),
                             ('vm_cores','9'), ('available_before','-1'), (None,None)]:
                with self.subTest(field=key):
                    changed = [dict(row) for row in rows]
                    if key is None:
                        changed.pop()
                    else:
                        changed[0][key] = bad
                    with path.open('w') as f:
                        writer = csv.DictWriter(f,fieldnames=rows[0])
                        writer.writeheader()
                        writer.writerows(changed)
                    with self.assertRaises(ValueError):
                        native.read(path)


if __name__ == '__main__':
    unittest.main()
