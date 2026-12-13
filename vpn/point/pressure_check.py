"""Exercise real point workers on private loopback with disposable credentials."""
import contextlib
import select
import socket
import subprocess
import sys
import time

from agent import datagram


def check(binary, case):
    if case not in ("pressure", "loss", "blackout"):
        raise ValueError("unknown pressure scenario")
    pressure = case == "pressure"
    blackout = case == "blackout"
    with contextlib.ExitStack() as stack:
        relay = stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
        relay.bind(("127.0.0.1", 0))
        workers, adapters, endpoints = [], [], []

        def stop(proc):
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=3)

        reservations = []
        for _ in range(2):
            sock = stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
            sock.bind(("127.0.0.1", 0))
            endpoints.append(sock.getsockname())
            reservations.append(sock)

        for role, address, reservation in zip(("server", "client"), endpoints, reservations):
            reservation.close()
            local, worker = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
            local.settimeout(1)
            adapters.append(stack.enter_context(local))
            with worker:
                worker.setblocking(False)
                worker.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 8192)
                proc = subprocess.Popen(
                    [binary, role, address[0], str(address[1]), "127.0.0.1",
                     str(relay.getsockname()[1]), str(worker.fileno())],
                    pass_fds=(worker.fileno(),), stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE, bufsize=0)
            stack.enter_context(proc.stdin)
            stack.enter_context(proc.stdout)
            stack.callback(stop, proc)
            workers.append(proc)

        active = set()
        streams = [p.stdout for p in workers]
        packet = datagram(True, 45000, b"x" * 1100)
        marker = datagram(True, 45000, b"recovered")
        dropped = sent = delivered = 0
        deadline = time.monotonic() + 9
        start = None
        while time.monotonic() < deadline:
            now = time.monotonic()
            drain = True
            if start is not None:
                elapsed = now - start
                drain = not pressure or elapsed > .4
                if not blackout and elapsed > (1 if pressure else 8):
                    adapters[0].send(marker)
                elif sent < elapsed * 500:
                    adapters[0].send(packet)
                    sent += 1
            inputs = [relay, *streams]
            if drain:
                inputs.append(adapters[1])
            ready, _, _ = select.select(inputs, [], [], .002)
            for fd in ready:
                if fd is relay:
                    data, source = relay.recvfrom(2048)
                    # Only controls are small during the measured interval.
                    # Keep forwarding large data in both loss scenarios.
                    if (start and not pressure and source == endpoints[0]
                            and len(data) < 80 and (blackout or dropped < 5)):
                        dropped += 1
                        continue
                    relay.sendto(data, endpoints[1 - endpoints.index(source)])
                elif fd is adapters[1]:
                    data = fd.recv(1500)
                    if data == marker and delivered > 100 and (pressure or dropped == 5):
                        if pressure and delivered >= sent:
                            raise RuntimeError("adapter never filled")
                        print(f"{case=}, {sent=}, {delivered=}, lost controls={dropped}", flush=True)
                        return
                    if data == packet:
                        delivered += 1
                else:
                    event = fd.read(1)
                    if event == b"P":
                        workers[streams.index(fd)].stdin.write(b"G")
                    elif event == b"R":
                        active.add(fd)
                        if len(active) == 2:
                            start = time.monotonic()
                            deadline = start + 12
                    else:
                        if blackout and not event and start and dropped >= 5 and delivered > 100:
                            elapsed = time.monotonic() - start
                            if 5 <= elapsed <= 7.5:
                                print(f"Blackout closed after {elapsed:.2f}s with {delivered} data packets")
                                return
                        raise RuntimeError(f"worker closed: {case=}, {sent=}, {delivered=}, {dropped=}")
        raise TimeoutError("no recovery on original DTLS association")


if __name__ == "__main__":
    for case in sys.argv[2:] or ["pressure", "loss", "blackout"]:
        check(sys.argv[1], case)
