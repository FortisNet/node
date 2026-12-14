"""Check the native build on inherited loopback listeners and disposable storage."""
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

from operations_routes_test import request, stop

root = Path(__file__).resolve().parents[1]

removed = {
    ("GET", "/wireguard"), ("GET", "/wireguard.json"), ("GET", "/wireguard-history.json"),
    ("POST", "/api/v1/wireguard/peers"), ("GET", "/api/v1/wireguard/peers/me"),
    ("DELETE", "/api/v1/wireguard/peers/me"),
}


def probe(binary, directory):
    directory.mkdir()
    (directory / "data").mkdir()
    (directory / "wireguard.json").write_text('{"enabled":false}')
    env = {k: v for k, v in os.environ.items() if not k.startswith("FORTIS_")}
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        port = listener.getsockname()[1]
        env.update(FORTIS_LISTEN_FDS=f"{port}={listener.fileno()}",
                   FORTIS_RELEASE_STATUS_DIR=str(directory), FORTIS_KV_DIR=str(directory / "data"))
        env["FORTIS_WIREGUARD_SOCKET"] = "/run/fortis-wireguard/control.sock"
        process = subprocess.Popen([binary, str(port)], pass_fds=(listener.fileno(),), env=env,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        listener.close()
        try:
            assert request(port, "/api")[0] == 200
            for path in ("/openapi.yaml", "/docs", "/assets/api-explorer.json"):
                status, _, body = request(port, path)
                assert status == 200 and b"wireguard" not in body.lower(), path
            for method, path in removed:
                status = request(port, path, method=method)[0]
                assert status == 404, (method, path, status)
        except OSError:
            if process.poll() is not None:
                print(process.stderr.read().decode(), file=sys.stderr)
            raise
        finally:
            if process.poll() is None:
                stop(process)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        probe(root / "build/fortis_node", Path(tmp) / "node")
    print("Retired peer routes, stale reports and API entries are absent")
