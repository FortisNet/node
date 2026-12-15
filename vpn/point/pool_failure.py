"""Crash one member of the disposable two-process shared gateway."""
import os
from pathlib import Path
import signal
import sys

from linux_check import check, wait_for


def running(pid):
    stat = Path(f"/proc/{pid}/stat")
    try:
        return stat.read_text().split()[2] != "Z"
    except FileNotFoundError:
        return False


def crash(role):
    check(os.getenv("FORTIS_DISPOSABLE_LAB") == "yes" and
          os.getenv("FW_SHARED_GATEWAY") == "yes" and
          Path.cwd() == Path("/run/fw"), "shared lab only")
    parent = int(Path("daemon.pid").read_text())
    check(parent > 1, "invalid broker")
    child, = map(int, Path(f"/proc/{parent}/task/{parent}/children").read_text().split())
    for pid in (parent, child):
        check(pid > 1 and Path(f"/proc/{pid}/comm").read_text().strip() == "fortiswired",
              "unexpected process")
    if role != "broker-restart":
        for slot in range(2):
            check(Path(f"/sys/class/net/fwpoint{slot}").exists(), "missing active interface")
    os.kill({"broker": parent, "broker-restart": parent, "worker": child}[role], signal.SIGKILL)
    wait_for(lambda: not running(parent) and not running(child), "surviving gateway process")
    ports = {row.split()[1].split(":")[1] for row in Path("/proc/net/udp").read_text().splitlines()[1:]}
    check(not ports.intersection({f"{port:04X}" for port in (41202, 41203)}), "orphan listener")


if __name__ == "__main__":
    crash(sys.argv[1])
