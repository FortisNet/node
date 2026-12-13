"""Compare two fortis-link builds on Linux loopback with disposable credentials."""
import contextlib
import csv
import resource
import socket
import statistics
import subprocess
import sys
import time
from pathlib import Path

from agent import datagram, wait_state


def stack_kib(pid):
    stack = False
    with Path(f"/proc/{pid}/smaps").open() as lines:
        for line in lines:
            if line.endswith("[stack]\n"):
                stack = True
            elif stack and line.startswith("Rss:"):
                return int(line.split()[1])
    raise RuntimeError("missing stack mapping")


def worker_cpu_us():
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    return round(1e6 * (usage.ru_utime + usage.ru_stime))


def run(binary, burst=False):
    with contextlib.ExitStack() as cleanup:
        reservations = [cleanup.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM)) for _ in range(2)]
        for sock in reservations:
            sock.bind(("127.0.0.1", 0))
        ports = [str(sock.getsockname()[1]) for sock in reservations]
        workers, adapters = [], []
        for i, role in enumerate(("server", "client")):
            reservations[i].close()
            adapter, packet = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
            adapters.append(cleanup.enter_context(adapter))
            adapter.settimeout(2)
            with packet:
                packet.setblocking(False)
                proc = subprocess.Popen(
                    [binary, role, "127.0.0.1", ports[i], "127.0.0.1", ports[1 - i], str(packet.fileno())],
                    pass_fds=(packet.fileno(),), stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
            cleanup.enter_context(proc)
            cleanup.callback(proc.terminate)
            workers.append(proc)
        for proc in workers:
            wait_state(proc, b"P", 8, None)
            proc.stdin.write(b"G")
        for proc in workers:
            wait_state(proc, b"R", 6, None)

        # An oversized datagram with a valid MTU-sized prefix must never be forwarded.
        for i in range(2):
            adapters[i].send(datagram(i == 0, 45000, bytes(1392)) + bytes(256))
        timings = []
        measured = 2500 if burst else 10000
        for n in range(200 + measured):
            size = (28, 64, 128, 512, 1024, 1420)[n % 6]
            packets = [datagram(server, 45000, bytes([n % 256]) * (size - 28)) for server in (True, False)]
            start = time.perf_counter_ns()
            if burst:
                for _ in range(8):
                    adapters[0].send(packets[0])
                for _ in range(8):
                    if adapters[1].recv(2048) != packets[0]:
                        raise RuntimeError("burst packet mismatch")
            else:
                for adapter, data in zip(adapters, packets):
                    adapter.send(data)
                for i, adapter in enumerate(adapters):
                    if adapter.recv(2048) != packets[1 - i]:
                        raise RuntimeError("packet mismatch")
            if n >= 200:
                timings.append(time.perf_counter_ns() - start)
        return [*(stack_kib(proc.pid) for proc in workers), int(statistics.median(timings)), sorted(timings)[measured * 99 // 100 - 1]]


if __name__ == "__main__":
    burst = sys.argv[1:2] == ["--burst"]
    first, before, second, after = sys.argv[2:] if burst else sys.argv[1:]
    out = csv.writer(sys.stdout, lineterminator="\n")
    out.writerow(["trial", "build", "server_stack_kib", "client_stack_kib", "pair_p50_ns", "pair_p99_ns", "workers_cpu_us"])
    for trial in range(1, 7):
        builds = [(first, before), (second, after)]
        for mode, binary in (builds if trial % 2 else reversed(builds)):
            start = worker_cpu_us()
            metrics = run(binary, burst)
            out.writerow([trial, mode, *metrics, worker_cpu_us() - start])
