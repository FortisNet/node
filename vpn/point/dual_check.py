"""Kernel TCP and UDP over the dual exit. Only run on an internal Docker network."""
import contextlib
import ipaddress
import os
import secrets
import socket
import struct
import subprocess
import sys

from agent import open_tun, configure, wait_state
from exit_client import configure_v6, netlink
from linux_check import TUN, check, wait_for

# The server locally terminates the simulated public destination. Neither
# container has an uplink, so no external IPv6 service receives the probes.
TARGET = "2606:4700:4700::1111"
LEASE = "fd46:5700:1::1"


def respond(backend=False, mobile=False):
    if not backend:
        wait_for(TUN.exists, "gateway TUN")
    index = socket.if_nametoindex("lo" if backend else "fwpoint0")
    local = ipaddress.ip_address(TARGET).packed
    netlink(20, struct.pack("=BBBBIHH16s", socket.AF_INET6, 128, 2, 0, index, 20, 1, local))
    with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as udp, \
            socket.create_server((TARGET, 18443), family=socket.AF_INET6) as tcp:
        udp.bind((TARGET, 15353))
        while True:
            udp.settimeout(None if mobile else 10)
            tcp.settimeout(10)
            data, source = udp.recvfrom(2048)
            check(source[0] == LEASE, "lease")
            udp.sendto(data, source)
            try:
                stream, peer = tcp.accept()
                with stream:
                    check(peer[0] == LEASE, "TCP lease")
                    stream.settimeout(10)
                    if mobile:
                        print("One TCP connection accepted", flush=True)
                    while data := stream.recv(8192):
                        stream.sendall(data)
            except (TimeoutError, ConnectionError):
                if not mobile:
                    raise
            if not mobile:
                return


def exercise(local, server):
    with open_tun() as tun, contextlib.ExitStack() as stack:
        os.set_blocking(tun.fileno(), False)
        worker = subprocess.Popen(["./fortis-link", "exit-client", local, "41501", server, "41202",
                                   str(tun.fileno())], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  bufsize=0, pass_fds=(tun.fileno(),))
        stack.enter_context(worker)
        stack.callback(worker.terminate)
        wait_state(worker, b"P", 10, None)
        wait_state(worker, b"\x01", 2, None)
        configure(False)
        configure_v6(1)
        worker.stdin.write(b"G")
        wait_state(worker, b"R", 5, None)
        with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as udp:
            udp.settimeout(.25)
            payload = secrets.token_bytes(1372)
            for _ in range(12):
                udp.sendto(payload, (TARGET, 15353))
                try:
                    data, source = udp.recvfrom(2048)
                    check(data == payload and source[0] == TARGET, "IPv6 UDP")
                    break
                except TimeoutError:
                    continue
            else:
                raise RuntimeError("IPv6 UDP timeout")
        with socket.create_connection((TARGET, 18443), 5) as tcp:
            payload = secrets.token_bytes(131072)
            tcp.sendall(payload)
            tcp.shutdown(socket.SHUT_WR)
            with tcp.makefile("rb") as source:
                check(source.read() == payload, "IPv6 TCP")
        worker.stdin.write(b"X")
        check(worker.wait(timeout=2) == 0, "shutdown")
    wait_for(lambda: not TUN.exists(), "IPv6 TUN retained")
    print("Dual exit passed IPv6 full-MTU UDP, TCP and route teardown")


if __name__ == "__main__":
    check(os.environ.get("FORTIS_DISPOSABLE_LAB") == "yes", "lab only")
    if sys.argv[1:] == ["mobile"]:
        respond(True, True)
    elif sys.argv[1:] in (["server"], ["backend"]):
        respond(sys.argv[1] == "backend")
    else:
        exercise(*sys.argv[1:])
