"""Test-only lifecycle relay for a Docker guest on a different kernel.

Only the host process invokes Docker. No container receives a Docker socket.
The guest accepts the same two one-byte commands as the native client agent.
"""
import os
from pathlib import Path
import select
import socket
import subprocess
import sys
import tempfile


def pump(control, source, target):
    while True:
        reads = select.select((source, control), (), (), 30)[0]
        if source in reads:
            data = os.read(source, 1)
            if not data:
                return
            control.sendall(data)
        if control in reads:
            data = control.recv(1)
            if not data:
                return
            os.write(target, data)


def guest():
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as control:
        control.connect("/run/fw/control")
        pump(control, 0, 1)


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
            with subprocess.Popen(command, cwd=app, env=env) as tests:
                listener.settimeout(.2)
                while tests.poll() is None:
                    try:
                        conn, _ = listener.accept()
                    except socket.timeout:
                        continue
                    with conn:
                        cmd = ["docker", "exec", "-i", container, "python3", "-B", "/point/relay.py"]
                        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as pipe:
                            try:
                                pump(conn, pipe.stdout.fileno(), pipe.stdin.fileno())
                            except (BrokenPipeError, ConnectionResetError):
                                pass
                return tests.returncode


if __name__ == "__main__":
    if len(sys.argv) == 1:
        guest()
    else:
        sys.exit(host(sys.argv[1], Path(sys.argv[2]), sys.argv[3:] == ["run"]))
