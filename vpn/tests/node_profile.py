"""Check the two native builds on inherited loopback listeners and disposable storage."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tests"))
from operations_routes_test import request, stop

removed = {
    ("GET", "/wireguard"), ("GET", "/wireguard.json"), ("GET", "/wireguard-history.json"),
    ("POST", "/api/v1/wireguard/peers"), ("GET", "/api/v1/wireguard/peers/me"),
    ("DELETE", "/api/v1/wireguard/peers/me"),
}


def probe(binary, directory, *, legacy=False, incompatible=False):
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
        if incompatible:
            env["FORTIS_WIREGUARD_SOCKET"] = "/run/fortis-wireguard/control.sock"
        process = subprocess.Popen([binary, str(port)], pass_fds=(listener.fileno(),), env=env,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        listener.close()
        try:
            if incompatible:
                _, err = process.communicate(timeout=10)
                assert process.returncode == 2 and b"Legacy VPN helper" in err, err
                return
            assert request(port, "/api")[0] == 200
            for path in ("/openapi.yaml", "/docs", "/assets/api-explorer.json"):
                status, _, body = request(port, path)
                assert status == 200 and (b"wireguard" in body.lower()) == legacy, path
            operations = json.loads(body)["operations"].values()
            result = {(op["method"].upper(), op["path"]) for op in operations}
            if legacy:
                assert request(port, "/wireguard.json")[0] == 200
            else:
                for method, path in removed:
                    status = request(port, path, method=method)[0]
                    assert status == 404, (method, path, status)
            return result
        except OSError:
            if process.poll() is not None:
                print(process.stderr.read().decode(),file=sys.stderr)
            raise
        finally:
            if process.poll() is None:
                stop(process)


if __name__ == "__main__":
    stripped = root / "build/without-wireguard/fortis_node"
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp)
        probe(stripped, base / "incompatible", incompatible=True)
        new = probe(stripped, base / "new")
        old = probe(root / "build/fortis_node", base / "old", legacy=True)
        assert old - new == removed and not new - old, (old - new, new - old)
        print(f"Verified removal of six operations, retained {len(new)} and rejected old helper configuration")
