#!/usr/bin/env python3
import gzip
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import peer_history


class PeerHistoryTest(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        for name in ("one", "two", "other"):
            subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                            "-subj", f"/CN={name}", "-keyout", str(self.root / f"{name}.key"),
                            "-out", str(self.root / f"{name}.pem")], check=True, capture_output=True)
        self.policy("one", "two", "two")
        self.policy("two", "one", "one")
        self.row = {"chain": "ethereum", "token_id": "erc20:0x0000000000000000000000000000000000000001",
                    "source": "chain-rpc", "observed_at_ms": int(time.time() * 1000) - 1000,
                    "name": "Fixture Token", "symbol": "FXT"}
        (self.root / "rows").write_text(json.dumps(self.row) + "\n")

    def policy(self, owner, peer, certificate, sources=None):
        policy = {"identity": owner, "certificate": f"{owner}.pem",
                  "peers": {peer: {"certificate": f"{certificate}.pem",
                                   "sources": {"token-catalog": sources or ["chain-rpc"]}}}}
        (self.root / f"{owner}.json").write_text(json.dumps(policy))

    def call(self, action, owner, peer, source, output):
        return subprocess.run([sys.executable, str(ROOT / "scripts/peer_history.py"), action,
                               "--dataset", "token-catalog", "--peer", peer,
                               "--policy", str(self.root / f"{owner}.json"),
                               "--key", str(self.root / f"{owner}.key"),
                               "--input", str(self.root / source), "--output", str(self.root / output)],
                              capture_output=True, text=True)

    def test_two_peer_exchange_and_reject_changed_or_wrongly_signed_bundle(self):
        published = self.call("publish", "one", "two", "rows", "sealed")
        self.assertEqual(published.returncode, 0, published.stderr)
        received = self.call("receive", "two", "one", "sealed", "verified")
        self.assertEqual(received.returncode, 0, received.stderr)
        self.assertEqual(json.loads((self.root / "verified/manifest.json").read_text())["months"], 6)
        with gzip.open(self.root / "verified/records.jsonl.gz", "rt") as file:
            self.assertEqual(json.loads(file.read()), self.row)
        self.policy("two", "one", "other")
        self.assertNotEqual(self.call("receive", "two", "one", "sealed", "wrong-pin").returncode, 0)
        self.assertFalse((self.root / "wrong-pin").exists())
        self.policy("two", "one", "one")
        self.policy("other", "one", "one")
        self.assertNotEqual(self.call("receive", "other", "one", "sealed", "wrong-peer").returncode, 0)
        sealed = (self.root / "sealed").read_bytes()
        (self.root / "short").write_bytes(sealed[:-10])
        self.assertNotEqual(self.call("receive", "two", "one", "short", "incomplete").returncode, 0)
        self.assertFalse((self.root / "incomplete").exists())

    def test_source_and_field_allowlists(self):
        with self.assertRaisesRegex(ValueError, "source is not allowed"):
            peer_history.validate_record(self.row, "token-catalog", ["another-provider"])
        with self.assertRaisesRegex(ValueError, "unexpected fields"):
            peer_history.validate_record(dict(self.row, private_key="fixture"), "token-catalog", ["chain-rpc"])

    def test_combined_wire_budget_is_strict(self):
        with patch.object(peer_history, "WIRE_LIMIT", 20):
            a, b = self.root / "a", self.root / "b"
            a.write_bytes(b"a" * 10)
            b.write_bytes(b"b" * 10)
            with self.assertRaisesRegex(ValueError, "combined transfer budget"):
                peer_history.check_budget([a, b])


if __name__ == "__main__":
    unittest.main()
