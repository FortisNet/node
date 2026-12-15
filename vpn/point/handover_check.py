"""Hold one TCP stream over a rejected candidate and two real DTLS replacements."""
from contextlib import ExitStack
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import time

from agent import open_tun, configure, wait_state, SERVER
from linux_check import check


def run(local, server):
    check(os.environ.get("FORTIS_DISPOSABLE_LAB") == "yes", "lab only")
    with ExitStack() as resources:
        tun = resources.enter_context(open_tun())
        os.set_blocking(tun.fileno(), False)
        binary = str(Path("fortis-link").resolve())

        def start(port, directory="."):
            worker = subprocess.Popen([binary, "pool-client", local, str(port), server,
                                       "41202", str(tun.fileno())], cwd=directory,
                                      stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      bufsize=0, pass_fds=(tun.fileno(),))
            resources.enter_context(worker)
            resources.callback(worker.terminate)
            return worker

        def offer(worker):
            wait_state(worker, b"P", 10, None)
            wait_state(worker, b"\x01", 1, None)

        def grant(worker):
            worker.stdin.write(b"G")
            wait_state(worker, b"R", 6, None)

        active = start(41501)
        offer(active)
        configure(False)
        grant(active)
        for _ in range(30):
            try:
                stream = resources.enter_context(socket.create_connection((SERVER, 18443), 5))
                break
            except ConnectionRefusedError:
                time.sleep(.05)
        else:
            raise RuntimeError("echo unavailable")
        reader = resources.enter_context(stream.makefile("rb"))
        original = stream.getsockname()
        index = socket.if_nametoindex("fwpoint0")

        def exchange():
            payload = secrets.token_bytes(65536)
            stream.sendall(payload)
            check(reader.read(len(payload)) == payload, "stream corruption")
            check(stream.getsockname() == original and socket.if_nametoindex("fwpoint0") == index,
                  "client adapter replaced")

        exchange()
        bad = start(41502, "wrong")
        try:
            offer(bad)
        except ConnectionError:
            pass
        else:
            raise RuntimeError("wrong pin accepted")
        exchange()
        for port in (41503, 41504):
            candidate = start(port)
            offer(candidate)
            exchange()  # Original association still serves TCP during admission.
            parked = time.monotonic_ns()
            active.stdin.write(b"H")
            wait_state(active, b"H", 2, None)
            payload = secrets.token_bytes(1024)
            stream.sendall(payload)  # Queued while no worker can read the adapter.
            grant(candidate)
            active.stdin.close()
            check(active.wait(timeout=2) == 0, "old owner failed")
            active = candidate
            check(reader.read(len(payload)) == payload, "lost handover data")
            print(f"Park request to verified TCP echo {(time.monotonic_ns() - parked) / 1e6:.2f} ms")
            exchange()
        active.stdin.write(b"X")
        check(active.wait(timeout=2) == 0, "shutdown")
        print("One TCP stream survived a rejected candidate and two fresh pinned handovers")


if __name__ == "__main__":
    run(*sys.argv[1:])
