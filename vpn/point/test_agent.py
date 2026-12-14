"""Integration checks for the host packet adapter using disposable identities."""
import contextlib
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from agent import answer, datagram, listen, query, verify_dns

HERE = Path(__file__).resolve().parent
BINARY = Path(os.environ.get("FORTIS_LINK", HERE.parent / "build/fortis-link")).resolve()


def ports():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as a, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as b:
        for sock in (a, b):
            sock.bind(("127.0.0.1", 0))
        return str(a.getsockname()[1]), str(b.getsockname()[1])


def stop(process):
    process.terminate()
    try:
        process.wait(4)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


@contextlib.contextmanager
def agents(wrong_pin=False):
    with tempfile.TemporaryDirectory(dir="/tmp") as scratch, contextlib.ExitStack() as stack:
        root = Path(scratch)
        subprocess.run(["sh", HERE.parent / "tests/credentials.sh"], cwd=root, check=True)
        client, server = ports()
        path = root / "control"
        for role, local, peer in (("server", server, client), ("client", client, server)):
            creds = root / role
            creds.mkdir(mode=0o700)
            for name in ("ca.pem", "client.pem", "server.pem", role + ".key"):
                source = "alternate.pem" if wrong_pin and role == "server" and name == "client.pem" else name
                shutil.copyfile(root / source, creds / name)
            args = [sys.executable, "-B", HERE / "agent.py", role, "--binary", BINARY,
                    "--credentials", creds, "--local", "127.0.0.1", local, "--peer", "127.0.0.1", peer]
            if role == "client":
                args.extend(["--control", path])
            child = subprocess.Popen(args)
            stack.callback(stop, child)
        for _ in range(150):
            if path.is_socket():
                break
            time.sleep(.02)
        if not path.is_socket():
            raise RuntimeError("agent unavailable")
        time.sleep(.15)
        yield str(path)


class AgentTest(unittest.TestCase):
    def control(self, path):
        conn = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.addCleanup(conn.close)
        conn.settimeout(16)
        conn.connect(path)
        return conn

    def test_dns_format(self):
        data = query(bytes.fromhex("abcd"))
        self.assertEqual(len(data), 29)
        self.assertEqual(answer(data[:2])[-4:], bytes([192, 0, 2, 2]))
        packet = datagram(False, 50000, data)
        self.assertEqual(packet[28:], data)
        self.assertEqual(packet[22:24], b"\0\x35")
        self.assertEqual(int.from_bytes(packet[2:4], "big"), len(packet))

    def test_shared_control_directory_refused(self):
        with tempfile.TemporaryDirectory(dir="/tmp") as root:
            Path(root).chmod(0o755)
            with self.assertRaises(ValueError):
                listen(SimpleNamespace(control=str(Path(root) / "control")))

    def test_wrong_dns_transaction_and_address_rejected(self):
        with contextlib.ExitStack() as stack:
            def pair():
                return [stack.enter_context(s) for s in socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)]

            adapter, peer = pair()
            stdout, _ = pair()
            control, _ = pair()
            for _ in range(4):
                peer.send(answer(b"ab"))
            peer.send(answer(b"cd")[:-1] + bytes([3]))
            with patch("agent.secrets.token_bytes", return_value=b"cd"):
                with self.assertRaises(ConnectionError):
                    verify_dns(SimpleNamespace(stdout=stdout), adapter, True, control)
            for _ in range(5):
                self.assertEqual(peer.recv(1500), query(b"cd"))

    def test_round_trip_and_reconnect(self):
        with agents() as path:
            self.assertEqual(Path(path).stat().st_mode & 0o077, 0)
            with self.control(path) as ctl:
                ctl.sendall(b"?")
                self.assertEqual(ctl.recv(1), b"")
            for _ in range(2):
                with self.control(path) as ctl:
                    ctl.sendall(b"C")
                    self.assertEqual(ctl.recv(1), b"D")
                    ctl.sendall(b"X")
                    self.assertEqual(ctl.recv(1), b"X")
                time.sleep(.4)

    def test_same_name_wrong_pin_never_activates(self):
        with agents(wrong_pin=True) as path, self.control(path) as ctl:
            ctl.sendall(b"C")
            self.assertEqual(ctl.recv(1), b"")


if __name__ == "__main__":
    unittest.main()
