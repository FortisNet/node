#!/usr/bin/env python3
"""Exercise the public reports and the inherited audit socket over real HTTP."""
from pathlib import Path
import socket
import sys
import time
import tempfile

from operations_routes_test import request, start, stop


def main():
    with tempfile.TemporaryDirectory(prefix="fortis-firewall-routes-") as temporary:
        root = Path(temporary)
        public = root / "public"
        public.mkdir()
        receiver, sender = socket.socketpair(type=socket.SOCK_DGRAM)
        with receiver, sender:
            receiver.settimeout(3)
            process, port = start(
                sys.argv[1],
                root / "kv",
                {
                    "FORTIS_RELEASE_STATUS_DIR": str(public),
                    "FORTIS_FIREWALL_AUDIT_FD": str(sender.fileno()),
                    "FORTIS_NATIVE_ADDRESS_CANARY": "0",
                },
                pass_fds=(sender.fileno(),),
            )
            try:
                status, _, _ = request(port, "/firewall")
                assert status == 503
                assert receiver.recv(256).split() == [b"127.0.0.1", b"GET", b"503", b"/firewall"]
                (public / "firewall.html").write_bytes(b"<!doctype html><title>Firewall</title>")
                (public / "firewall.json").write_bytes(b'{"sources":[]}')
                (public / "firewall-kernel.json").write_bytes(b'{"available":false}')
                (public / "firewall-private.json").write_bytes(b"private fixture")
                status, headers, body = request(port, "/firewall.json?query=fixture-private",
                                                headers={"Authorization": "Bearer fixture-private"})
                assert (status, body) == (200, b'{"sources":[]}')
                assert headers["cache-control"] == "no-store"
                assert receiver.recv(256).split() == [b"127.0.0.1", b"GET", b"200", b"/firewall.json"]
                assert request(port, "/firewall-kernel.json", method="HEAD")[2] == b""
                assert receiver.recv(256).split() == [b"127.0.0.1", b"HEAD", b"200", b"/firewall-kernel.json"]
                status, _, body = request(port, "/firewall-private.json")
                assert status == 404 and b"private fixture" not in body
                assert receiver.recv(256).split() == [b"127.0.0.1", b"UNKNOWN", b"404", b"unmatched"]
            finally:
                stop(process)


def check_cumulative_drops(binary):
    with tempfile.TemporaryDirectory(prefix="fortis-firewall-counters-") as temporary:
        receiver, sender = socket.socketpair(type=socket.SOCK_DGRAM)
        with receiver, sender:
            sender.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 4096)
            process, port = start(
                binary,
                Path(temporary) / "kv",
                {
                    "FORTIS_FIREWALL_AUDIT_FD": str(sender.fileno()),
                    "FORTIS_FIREWALL_AUDIT_STATS": "1",
                    "FORTIS_NATIVE_ADDRESS_CANARY": "0",
                },
                pass_fds=(sender.fileno(),),
            )
            try:
                # Let the socket fill while verifying that HTTP still answers.
                for _ in range(96):
                    assert request(port, "/audit-counter-fixture")[0] == 404
                deadline = time.monotonic() + 12
                receiver.settimeout(1)
                while time.monotonic() < deadline:
                    try:
                        fields = receiver.recv(256).split()
                    except TimeoutError:
                        continue
                    if fields[0] == b"@stats":
                        dropped, early429, early503 = map(int, fields[1:])
                        if dropped:
                            assert early429 == early503 == 0
                            return
                raise AssertionError("no audit drop counter was reported")
            finally:
                stop(process)


if __name__ == "__main__":
    main()
    check_cumulative_drops(sys.argv[1])
