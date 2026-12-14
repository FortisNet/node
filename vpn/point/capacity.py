"""Fixed-size qualification with one isolated client namespace and real server TUNs."""
from contextlib import ExitStack
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys

from agent import SERVER, answer, datagram, query, wait_state
from linux_check import check

SLOTS = range(1, 33)


def host(slot):
    return f"192.0.2.{1 if slot == 1 else slot + 1}"


def dns():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        # The Linux gateway assigns SERVER only after the first client connects.
        sock.setsockopt(socket.IPPROTO_IP, getattr(socket, "IP_FREEBIND", 15), 1)
        sock.bind((SERVER, 53))
        Path("dns-ready").touch()
        sock.settimeout(12)
        while True:
            data, source = sock.recvfrom(1500)
            slot = source[1] - 50000
            check(slot in SLOTS and source[0] == host(slot), "source crossed lease")
            check(data == query(data[:2]), "unexpected request")
            sock.sendto(answer(data[:2]), source)


def exercise(local, server):
    with ExitStack() as stack:
        workers, packets = {}, {}
        for i in SLOTS:
            adapter, worker = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
            packets[i] = stack.enter_context(adapter)
            adapter.settimeout(3)
            with worker:
                worker.setblocking(False)
                process = subprocess.Popen(
                    [str(Path("fortis-link").resolve()), "pool-client", local, str(42000 + i),
                     server, str(41201 + i), str(worker.fileno())],
                    cwd=str(i), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                    pass_fds=(worker.fileno(),), bufsize=0)
            workers[i] = stack.enter_context(process)
            stack.callback(process.terminate)
        for i, process in workers.items():
            wait_state(process, b"P", 10, None)
            wait_state(process, bytes([i]), 2, None)
        for process in workers.values():
            process.stdin.write(b"G")
        for process in workers.values():
            wait_state(process, b"R", 6, None)
        for _ in range(16):
            tokens = {i: secrets.token_bytes(2) for i in SLOTS}
            for i in SLOTS:
                packets[i].send(datagram(False, 50000 + i, query(tokens[i]), client=host(i)))
            for i in SLOTS:
                reply = packets[i].recv(1500)
                check(reply[12:20] == socket.inet_aton(SERVER) + socket.inet_aton(host(i)) and
                      reply[28:] == answer(tokens[i]), "incorrect delivery")
        for process in workers.values():
            process.stdin.write(b"X")
        for process in workers.values():
            check(process.wait(timeout=5) == 0, "client shutdown")
        print("32 distinct pinned clients, 512 verified DNS exchanges")


if __name__ == "__main__":
    check(os.getenv("FORTIS_DISPOSABLE_LAB") == "yes" and
          os.getenv("FW_SHARED_GATEWAY") == "yes", "isolated shared gateway required")
    if sys.argv[1:] == ["dns"]:
        dns()
    else:
        exercise(*sys.argv[1:])
