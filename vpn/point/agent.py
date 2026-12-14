"""Controller for one pre-provisioned, isolated FortisWire test link.

The Flutter socket carries lifecycle commands only. The remote endpoint, pins,
adapter and role are fixed at startup. No discovery or public control listener.
"""
import argparse
import contextlib
import fcntl
import os
from pathlib import Path
import secrets
import select
import signal
import socket
import struct
import subprocess
import sys
import time

CLIENT, SERVER = "192.0.2.1", "192.0.2.2"
QUESTION = b"\x06fortis\x04test\0\0\1\0\1"
DEVICE = b"fwpoint0"


def query(transaction):
    return transaction + bytes.fromhex("01000001000000000000") + QUESTION


def answer(transaction):
    return (transaction + bytes.fromhex("81800001000100000000") + QUESTION +
            bytes.fromhex("c00c00010001000000000004") + socket.inet_aton(SERVER))


def datagram(server, port, payload, *, client=CLIENT):
    """Build the one fixed diagnostic flow when the host has no TUN adapter."""
    src, dst = (SERVER, client) if server else (client, SERVER)
    ports = (53, port) if server else (port, 53)
    ip = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 28 + len(payload), 0, 0x4000, 64, 17, 0,
                     socket.inet_aton(src), socket.inet_aton(dst))
    total = sum(struct.unpack("!10H", ip))
    while total >> 16:
        total = (total & 65535) + (total >> 16)
    return (ip[:10] + struct.pack("!H", total ^ 65535) + ip[12:] +
            struct.pack("!HHHH", *ports, len(payload) + 8, 0) + payload)


def open_tun():
    if sys.platform != "linux" or os.getenv("FORTIS_DISPOSABLE_LAB") != "yes":
        raise ValueError("TUN requires the isolated Linux lab")
    tun = open("/dev/net/tun", "r+b", buffering=0)
    try:
        # TUNSETIFF with IFF_TUN | IFF_NO_PI | IFF_TUN_EXCL. Never attach to an existing device.
        fcntl.ioctl(tun, 0x400454ca, struct.pack("16sH22x", DEVICE, 0x9001))
        return tun
    except BaseException:
        tun.close()
        raise


def configure(server, client=CLIENT):
    local, peer = (SERVER, client) if server else (client, SERVER)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as control:
        for cmd, address in ((0x8916, local), (0x891c, "255.255.255.255"), (0x8918, peer)):
            req = struct.pack("16sH2x4s16x", DEVICE, socket.AF_INET, socket.inet_aton(address))
            fcntl.ioctl(control, cmd, req)
        fcntl.ioctl(control, 0x8922, struct.pack("16si20x", DEVICE, 1420))
        fcntl.ioctl(control, 0x8914, struct.pack("16sH22x", DEVICE, 0x91))


def wait_state(worker, state, seconds, control):
    inputs = [worker.stdout] if control is None else [worker.stdout, control]
    ready = select.select(inputs, [], [], seconds)[0]
    if control in ready or worker.stdout not in ready or worker.stdout.read(1) != state:
        raise ConnectionError("link setup failed")


@contextlib.contextmanager
def link(args, control=None):
    server = args.role == "server"
    with contextlib.ExitStack() as stack:
        adapter = None
        if args.tun:
            packet = stack.enter_context(open_tun())
        else:
            packet, adapter = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
            stack.enter_context(packet)
            stack.enter_context(adapter)
        os.set_blocking(packet.fileno(), False)
        internet = getattr(args, "internet", False)
        pooled = internet or getattr(args, "pool", False)
        if pooled and (server or not args.tun):
            raise ValueError("pool requires a Linux TUN client")
        role = "exit-client" if internet else "pool-client" if pooled else args.role
        cmd = [args.binary, role, *args.local, *args.peer, str(packet.fileno())]
        worker = subprocess.Popen(cmd, cwd=args.credentials, stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, bufsize=0, pass_fds=(packet.fileno(),))
        try:
            # The worker owns the last TUN descriptor. Exit removes its route.
            packet.close()
            wait_state(worker, b"P", 13, control)
            if args.tun:
                client = CLIENT
                if pooled:
                    if not select.select([worker.stdout], [], [], 1)[0]:
                        raise ConnectionError("missing address assignment")
                    slot = int.from_bytes(worker.stdout.read(1), "big")
                    if not 1 <= slot <= 32:
                        raise ConnectionError("invalid address assignment")
                    client = f"192.0.2.{1 if slot == 1 else slot + 1}"
                configure(server, client)
                adapter = stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
                adapter.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, DEVICE + b"\0")
                adapter.bind((SERVER, 53) if server else (client, 0))
                if not server and not internet:
                    adapter.connect((SERVER, 53))
            worker.stdin.write(b"G")
            wait_state(worker, b"R", 6, control)
            if internet:
                from exit_client import route_default
                route_default()
                if os.getenv("FW_DUAL_STACK") == "yes":
                    from exit_client import configure_v6
                    configure_v6(slot)
            yield worker, adapter
        finally:
            with contextlib.suppress(OSError):
                worker.stdin.close()
            try:
                worker.wait(timeout=2)
            except subprocess.TimeoutExpired:
                worker.kill()
                worker.wait()
            worker.stdout.close()


def respond(worker, adapter, tun):
    while worker.poll() is None:
        reads = select.select([worker.stdout, adapter], [], [], 1)[0]
        if worker.stdout in reads:
            return
        if adapter not in reads:
            continue
        if tun:
            data, addr = adapter.recvfrom(1500)
            if addr[0] == CLIENT and data == query(data[:2]):
                adapter.sendto(answer(data[:2]), addr)
        else:
            packet = adapter.recv(1500)
            if len(packet) < 30 or packet[9] != 17 or packet[22:24] != b"\0\x35":
                continue
            port = int.from_bytes(packet[20:22], "big")
            if port and packet[28:] == query(packet[28:30]):
                adapter.send(datagram(True, port, answer(packet[28:30])))


def verify_dns(worker, adapter, tun, control):
    transaction = secrets.token_bytes(2)
    port = 49152 + secrets.randbelow(16384)
    data, expected = query(transaction), answer(transaction)
    if not tun:
        data, expected = datagram(False, port, data), datagram(True, port, expected)
    for _ in range(5):
        adapter.send(data)
        ready = select.select([worker.stdout, adapter, control], [], [], .4)[0]
        if worker.stdout in ready or control in ready:
            break
        if adapter in ready and adapter.recv(1500) == expected:
            return
    raise ConnectionError("private DNS verification failed")


DESKTOP = Path("/run/fortiswire/control")


def desktop_allowed(conn, uid):
    size = struct.calcsize("3i")
    _, actual, _ = struct.unpack("3i", conn.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, size))
    return actual == uid


def serve_client(args, control):
    control.settimeout(3)
    desktop = getattr(args, "desktop_uid", None) is not None
    if control.recv(1) != (b"L" if desktop else b"C"):
        return
    with link(args, control) as (worker, adapter):
        if getattr(args, "internet", False):
            from exit_client import verify_internet
            verify_internet()
            if worker.poll() is not None:
                raise ConnectionError("worker exited during check")
            control.sendall(b"L" if desktop else b"E")
        else:
            verify_dns(worker, adapter, args.tun, control)
            control.sendall(b"T" if args.tun else b"D")
        while worker.poll() is None:
            ready = select.select([control, worker.stdout], [], [], 1)[0]
            if worker.stdout in ready:
                return
            if control in ready:
                if control.recv(1) != b"X":
                    return
                break
        else:
            return
    control.sendall(b"X")


def listen(args):
    path = Path(args.control)
    directory = path.parent.stat()
    uid = getattr(args, "desktop_uid", None)
    if uid is not None:
        if (sys.platform != "linux" or os.getuid() != 0 or not 0 < uid < 2**31 or
                not args.internet or path != DESKTOP or path.parent.resolve() != DESKTOP.parent or
                directory.st_uid != 0 or directory.st_mode & 0o777 != 0o711):
            raise ValueError("invalid desktop control directory or identity")
    elif not path.is_absolute() or directory.st_uid != os.getuid() or directory.st_mode & 0o077:
        raise ValueError("control socket requires an absolute path in an owner-only directory")
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
        listener.bind(str(path))
        try:
            if uid is not None:
                os.chmod(path, 0o600)
                os.chown(path, uid, -1)
            listener.listen(1)
            print("listening", flush=True)
            while True:
                conn, _ = listener.accept()
                with conn:
                    try:
                        if uid is not None and not desktop_allowed(conn, uid):
                            continue
                        serve_client(args, conn)
                    except OSError as error:
                        print(f"connection closed ({error})", file=sys.stderr)
        finally:
            path.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("role", choices=("server", "client"))
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--credentials", type=Path, required=True)
    parser.add_argument("--local", nargs=2, required=True)
    parser.add_argument("--peer", nargs=2, required=True)
    parser.add_argument("--control")
    parser.add_argument("--desktop-uid", type=int)
    parser.add_argument("--tun", action="store_true")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--pool", action="store_true")
    mode.add_argument("--internet", action="store_true")
    args = parser.parse_args()
    if (args.pool or args.internet) and (not args.tun or args.role != "client"):
        parser.error("lease modes require client --tun")
    args.binary = args.binary.resolve(strict=True)
    if bool(args.control) != (args.role == "client"):
        parser.error("only the client requires --control")
    os.umask(0o077)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    if args.role == "client":
        listen(args)
    else:
        while True:
            try:
                with link(args) as (worker, adapter):
                    respond(worker, adapter, args.tun)
            except OSError:
                print("server link closed", file=sys.stderr)
            time.sleep(.15)


if __name__ == "__main__":
    main()
