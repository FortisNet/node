"""Exercise the actual shared daemon in a two-device namespace."""
import os
from pathlib import Path
import socket
import sys
import time

from linux_check import TUN, check, connect, wait_for


def cycle():
    interfaces = set()
    for i in range(32):
        with connect() as ctl:
            index = socket.if_nametoindex("fwpoint0")
            check(index not in interfaces, "stale client interface")
            interfaces.add(index)
            # Alternate an explicit disconnect with an application disappearing.
            if i % 2:
                ctl.sendall(b"X")
                check(ctl.recv(1) == b"X", "disconnect failed")
        wait_for(lambda: not TUN.exists(), "stale client route")
        time.sleep(.3)
    print("32 authenticated reconnects with independent DNS and route teardown passed")


def descriptors():
    # Sample after the last client disappears and the UDP listener is restored.
    wait_for(lambda: not Path("/sys/class/net/fwpoint1").exists(), "stale second adapter")
    time.sleep(.4)
    processes = sorted(entry.parent for entry in Path("/proc").glob("[0-9]*/comm")
                       if entry.read_text().strip() == "fortiswired")
    check(len(processes) == 2, "unexpected daemon tree")
    print(*(f"{proc.name}:{len(list((proc / 'fd').iterdir()))}" for proc in processes))


if __name__ == "__main__":
    check(os.environ.get("FORTIS_DISPOSABLE_LAB") == "yes" and
          os.environ.get("FW_SHARED_GATEWAY") == "yes", "shared lab only")
    if sys.argv[1:] == ["descriptors"]:
        descriptors()
    elif sys.argv[1:] == ["cycle"]:
        cycle()
    else:
        raise ValueError("unknown test")
