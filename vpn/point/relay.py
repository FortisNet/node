"""Private lifecycle and optional fixed HTTPS test sockets for a Linux guest.

Only the host process invokes Docker. No container receives a Docker socket.
The guest accepts the same two one-byte commands as the native client agent.
"""
import contextlib
import threading
import os
from pathlib import Path
import select
import socket
import subprocess
import sys
import tempfile


def pump(control, source, target, chunk=16384):
    while True:
        reads = select.select((source, control), (), (), 30)[0]
        if source in reads:
            data = os.read(source, chunk)
            if not data:
                return
            control.sendall(data)
        if control in reads:
            data = control.recv(chunk)
            if not data:
                return
            remaining = memoryview(data)
            while remaining:
                remaining = remaining[os.write(target, remaining):]


def guest():
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as control:
        control.connect("/run/fw/control")
        pump(control, 0, 1)


def proxy(conn, container, web=False):
    program = ["/point/exit_client.py", "web"] if web else ["/point/relay.py"]
    cmd = ["docker", "exec", "-i", container, "python3", "-B", *program]
    with conn, subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as pipe:
        try:
            pump(conn, pipe.stdout.fileno(), pipe.stdin.fileno())
        except (BrokenPipeError, ConnectionResetError, TimeoutError):
            pass


@contextlib.contextmanager
def web_listener(path, container):
    if os.environ.get("FORTISWIRE_INTERNET") != "yes":
        yield
        return
    done = threading.Event()
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
        listener.bind(path + ".web")
        listener.listen(1)
        listener.settimeout(.2)

        def serve():
            while not done.is_set():
                try:
                    conn, _ = listener.accept()
                except socket.timeout:
                    continue
                conn.settimeout(10)
                proxy(conn, container, True)

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        try:
            yield
        finally:
            done.set()
            thread.join(1)


def host(container, app, interactive):
    base = Path("/tmp")
    if interactive and sys.platform == "darwin":
        base = Path.home() / "Library/Containers/io.fortisnet.fortisVpn/Data/tmp"
        if not base.is_dir():
            raise RuntimeError("Start the normal Flutter preview once to create the sandbox")
    with tempfile.TemporaryDirectory(prefix="fw-", dir=base) as directory:
        path = os.path.join(directory, "control")
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
            listener.bind(path)
            listener.listen(1)
            env = dict(os.environ, FORTISWIRE_CONTROL=path, FORTISWIRE_TUN="yes")
            command = ["flutter", "test", "--no-pub", "--reporter", "expanded", "test/fortis_link_test.dart"]
            if interactive:
                target = "macos" if sys.platform == "darwin" else "linux"
                command = ["flutter", "run", "--no-pub", "-d", target, "--dart-define=FORTISWIRE_CONTROL=" + path]
                if env.get("FORTISWIRE_INTERNET") == "yes":
                    command.append("--dart-define=FORTISWIRE_INTERNET=yes")
            with web_listener(path, container), subprocess.Popen(command, cwd=app, env=env) as tests:
                listener.settimeout(.2)
                while tests.poll() is None:
                    try:
                        conn, _ = listener.accept()
                    except socket.timeout:
                        continue
                    proxy(conn, container)
                return tests.returncode


if __name__ == "__main__":
    if len(sys.argv) == 1:
        guest()
    else:
        sys.exit(host(sys.argv[1], Path(sys.argv[2]), sys.argv[3:] == ["run"]))
