"""The disposable Linux client has no direct internet uplink."""
from pathlib import Path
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
