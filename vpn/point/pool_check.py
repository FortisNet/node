"""Two simultaneous pinned clients. Run only through linux-test.sh."""
import os
from pathlib import Path
import secrets
import socket
import sys
import time

from agent import SERVER, query, answer
from linux_check import TUN, check, connect, wait_for


def responder(index, client):
    device = f"fwpoint{index}"
    # An interface can be removed and re-created under the same name.
    while True:
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
                number = socket.if_nametoindex(device)
                sock.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, device.encode() + b"\0")
                sock.bind((SERVER, 53))
                sock.settimeout(.1)
                while socket.if_nametoindex(device) == number:
                    try:
                        data, addr = sock.recvfrom(1500)
                    except socket.timeout:
                        continue
                    if addr[0] == client and data == query(data[:2]):
                        sock.sendto(answer(data[:2]), addr)
        except OSError:
            time.sleep(.02)


def exercise(client):
    with connect() as control, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as dns:
        dns.settimeout(2)
        dns.connect((SERVER, 53))
        check(dns.getsockname()[0] == client, "incorrect assigned address")
        end = time.monotonic() + 60
        while time.monotonic() < end:
            tx = secrets.token_bytes(2)
            dns.send(query(tx))
            check(dns.recv(1500) == answer(tx), "lost isolated DNS reply")
            Path("live").touch()
            if Path("probe").exists():
                Path("probe").unlink()
                Path("ok").touch()
            if Path("finish").exists():
                control.sendall(b"X")
                check(control.recv(1) == b"X", "disconnect not acknowledged")
                break
            time.sleep(.05)
        else:
            raise RuntimeError("test deadline")
    wait_for(lambda: not TUN.exists(), "stale interface")
    Path("closed").touch()


if __name__ == "__main__":
    check(os.environ.get("FORTIS_DISPOSABLE_LAB") == "yes", "lab only")
    if sys.argv[1] == "dns":
        responder(int(sys.argv[2]), sys.argv[3])
    elif sys.argv[1] == "reject":
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as ctl:
            ctl.settimeout(15)
            ctl.connect("/run/fw/control")
            ctl.sendall(b"C")
            check(ctl.recv(1) == b"", "different certificate accepted")
        wait_for(lambda: not TUN.exists(), "unauthorized TUN")
    else:
        exercise(sys.argv[2])
