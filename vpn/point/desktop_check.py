"""Exercise direct desktop control inside the isolated Linux client only."""
import os
import socket

from agent import DESKTOP, desktop_allowed
from exit_client import verify_internet
from linux_check import TUN, check, wait_for


def request(command, expected, abandon=False):
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as ctl:
        ctl.settimeout(25)
        try:
            ctl.connect(str(DESKTOP))
        except PermissionError:
            if expected or os.getuid() == 10001:
                raise
            return
        ctl.sendall(command)
        try:
            reply = ctl.recv(1)
        except ConnectionResetError:
            reply = b""
        check(reply == expected, "unexpected desktop grant")
        if expected:
            verify_internet()
            if not abandon:
                ctl.sendall(b"X")
                check(ctl.recv(1) == b"X", "missing teardown receipt")
    if abandon:
        wait_for(lambda: not TUN.exists(), "client exit leaked a route")
    check(not TUN.exists(), "residual desktop TUN")


wait_for(DESKTOP.is_socket, "missing desktop listener")
# Check the independent kernel credential gate even when file mode denies connect.
a, b = socket.socketpair()
with a, b:
    check(not desktop_allowed(a, 10001), "wrong uid accepted")
request(b"L", b"")
os.chdir("/")
os.setgroups([])
os.setgid(10001)
os.setuid(10001)
request(b"C", b"")
request(b"L", b"L", abandon=True)
request(b"L", b"L")
print("Direct desktop control passed denial, HTTPS and teardown")
