#!/usr/bin/env python3
"""Run the real node, copy a checkpoint, and boot another node from that data."""

from contextlib import contextmanager
import json
import os
from pathlib import Path
import socket
import subprocess
from tempfile import TemporaryDirectory
import time
import urllib.request

NODE = Path("build/fortis_node").resolve()
FIXTURE = Path("build/kv_backup_fixture").resolve()
SERVICES = ("prices", "news", "ai", "wallet", "cross-chain", "stocks", "dash-payments", "sandbox")


@contextmanager
def serving(directory, listener=None):
    with socket.socket() as reserved:
        reserved.bind(("127.0.0.1", 0))
        port = reserved.getsockname()[1]
    env = {**os.environ, "FORTIS_KV_DIR": str(directory), "ATTESTATION_MODE": "development",
           "FORTIS_KV_DURABILITY": "rollback-marker"}
    env.pop("FORTIS_DATA_BACKUP_FD", None)
    descriptors = ()
    if listener is not None:
        descriptors = (listener.fileno(),)
        env["FORTIS_DATA_BACKUP_FD"] = str(listener.fileno())
    options = [value for service in SERVICES for value in ("--disable-service", service)]
    with subprocess.Popen([str(NODE), *options, str(port)], env=env, pass_fds=descriptors,
                          stdout=subprocess.DEVNULL, stderr=subprocess.PIPE) as process:
        try:
            url = f"http://127.0.0.1:{port}/healthz"
            deadline = time.monotonic() + 10
            while process.poll() is None and time.monotonic() < deadline:
                try:
                    with urllib.request.urlopen(url, timeout=.25) as response:
                        assert response.status == 200
                    break
                except OSError:
                    time.sleep(.05)
            else:
                raise AssertionError("node failed to become healthy")
            yield url, process.pid
            assert process.poll() is None
        except Exception:
            process.terminate()
            _, log = process.communicate(timeout=5)
            print(log.decode(errors="replace"))
            raise
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=5)


def main():
    with TemporaryDirectory() as directory:
        root = Path(directory)
        original, restored = root / "live", root / "restored"
        original.mkdir()
        restored.mkdir()
        subprocess.run([str(FIXTURE), "catalog", str(original)], check=True,
                       env={**os.environ, "FORTIS_KV_DURABILITY": "rollback-marker"})
        path = root / "data.sock"
        with socket.socket(socket.AF_UNIX) as listener:
            listener.bind(str(path))
            listener.listen(1)
            with serving(original, listener) as (url, pid):
                with socket.socket(socket.AF_UNIX) as client:
                    client.settimeout(5)
                    client.connect(str(path))
                    with client.makefile("rb") as checkpoint:
                        protocol, primary, prices = checkpoint.readline(96).split()
                        assert protocol == b"FORTIS-DATA/1" and prices == b"-"
                        size = int(primary)
                        assert 0 < size < 1024 * 1024
                        logs = checkpoint.read(size)
                        assert len(logs) == size and checkpoint.read(3) == b"OK\n"
                (restored / "fortis.kv").write_bytes(logs)
                with serving(restored) as (_, fresh_pid):
                    assert pid != fresh_pid
                    with urllib.request.urlopen(url, timeout=2) as response:
                        assert response.status == 200
        catalog = subprocess.check_output([str(NODE), "peer_catalog", str(restored)],
                                          env={**os.environ, "FORTIS_KV_DURABILITY": "rollback-marker"})
        assert json.loads(catalog) == {"chain": "ethereum", "token_id": "erc20:fixture",
                                       "source": "chain-rpc", "name": "Fixture Token",
                                       "symbol": "FXT", "observed_at_ms": 1796000000000}
    print("online checkpoint reopened by a fresh node; catalog exported only public fields")


if __name__ == "__main__":
    main()
