"""The disposable Linux client has no direct internet uplink."""
from pathlib import Path
import os
import socket
import sys

from exit_client import verify_internet
from linux_check import CONTROL, TUN, check, wait_for


def disconnected():
    check(not TUN.exists(), "residual TUN")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        try:
            probe.connect(("1.1.1.1", 53))
        except OSError:
            return
        raise RuntimeError("unexpected direct internet route")


disconnected()
wait_for(lambda: Path(CONTROL).is_socket(), "client unavailable")
with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as ctl:
    ctl.settimeout(25)
    ctl.connect(CONTROL)
    ctl.sendall(b"C")
    check(ctl.recv(1) == b"E", "internet route rejected")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.connect(("1.1.1.1", 53))
        check(probe.getsockname()[0] == "192.0.2.1", "incorrect DNS route")
    if os.getenv("FW_DNS_CHECK") == "yes":
        check(os.getenv("FORTIS_DISPOSABLE_LAB") == "yes", "isolated lab required")
        # The gateway checks both protocol counters. Timeout alone cannot
        # distinguish policy enforcement from an unresponsive resolver.
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
            udp.connect(("1.0.0.1", 53))
            check(udp.getsockname()[0] == "192.0.2.1", "alternate DNS route")
            udp.send(bytes(12))
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as tcp:
            tcp.settimeout(0.5)
            try:
                tcp.connect(("1.0.0.1", 53))
            except socket.timeout:
                pass
            else:
                raise RuntimeError("alternate DNS accepted")
    verify_internet()
    if sys.argv[1:] == ["loss"]:
        Path("exit-live").touch()
        check(ctl.recv(1) == b"", "peer loss failed")
    else:
        ctl.sendall(b"X")
        check(ctl.recv(1) == b"X", "disconnect failed")
disconnected()
if sys.argv[1:] == ["loss"]:
    Path("exit-closed").touch()
