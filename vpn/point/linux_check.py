"""Run only inside the two isolated test containers."""
from pathlib import Path
import os
import secrets
import socket
import sys
import time

from agent import CLIENT, SERVER, answer, query

CONTROL = "/run/fw/control"
TUN = Path("/sys/class/net/fwpoint0")


def check(value, reason):
    if not value:
        raise RuntimeError(reason)


def wait_for(check_fn, reason):
    for _ in range(120):
        if check_fn():
            return
        time.sleep(.05)
    raise RuntimeError(reason)


def connect():
    wait_for(lambda: Path(CONTROL).is_socket(), "agent missing")
    ctl = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    ctl.settimeout(20)
    ctl.connect(CONTROL)
    ctl.sendall(b"C")
    check(ctl.recv(1) == b"T", "no verified TUN link")
    return ctl


def echo():
    # Wait for the point address, never listen on the transport network.
    while True:
        try:
            with socket.create_server((SERVER, 18443)) as listener:
                with listener.accept()[0] as stream:
                    while data := stream.recv(8192):
                        stream.sendall(data)
        except OSError:
            time.sleep(.05)


def test():
    check(not TUN.exists(), "unexpected pre-existing interface")
    before = Path("/etc/resolv.conf").read_bytes()
    with connect() as ctl:
        check(TUN.exists(), "TUN missing")
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as dns:
            dns.settimeout(2)
            dns.connect((SERVER, 53))
            check(dns.getsockname()[0] == CLIENT, "wrong route")
            nonce = secrets.token_bytes(2)
            dns.send(query(nonce))
            check(dns.recv(1500) == answer(nonce), "private DNS")
        for attempt in range(20):
            try:
                stream = socket.create_connection((SERVER, 18443), timeout=4)
                break
            except ConnectionRefusedError:
                if attempt == 19:
                    raise
                time.sleep(.05)
        with stream:
            data = secrets.token_bytes(256 * 1024)
            stream.sendall(data)
            stream.shutdown(socket.SHUT_WR)
            check(stream.makefile("rb").read() == data, "TCP corruption")
        ctl.sendall(b"X")
        check(ctl.recv(1) == b"X", "disconnect")
    wait_for(lambda: not TUN.exists(), "stale tunnel")
    check(Path("/etc/resolv.conf").read_bytes() == before, "resolver changed")
    print("Private DNS, 256 KiB bidirectional TCP, explicit disconnect and cleanup passed", flush=True)
    time.sleep(.5)
    with connect():
        pass
    wait_for(lambda: not TUN.exists(), "client crash retained route")
    print("Reconnect and client disappearance passed", flush=True)
    time.sleep(.5)


if __name__ == "__main__":
    check(os.getenv("FORTIS_DISPOSABLE_LAB") == "yes", "isolated tests only")
    if sys.argv[1] == "echo":
        echo()
    elif sys.argv[1] == "loss":
        with connect() as connection:
            Path("active").touch()
            check(connection.recv(1) == b"", "expected EOF")
        wait_for(lambda: not TUN.exists(), "peer failure retained route")
        Path("closed").touch()
    else:
        test()
