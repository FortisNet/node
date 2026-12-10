#!/usr/bin/env python3
"""Exercise the deployment country code on both native health listeners."""

import json
import os
import socket
import subprocess
import sys
import tempfile
import time

from smoke import exchange


def check_health(binary, country, healthy, expected):
    with socket.socket() as main, socket.socket() as isolated:
        main.bind(("127.0.0.1", 0))
        isolated.bind(("127.0.0.1", 0))
        port, health_port = (listener.getsockname()[1] for listener in (main, isolated))

    with tempfile.TemporaryDirectory(prefix="fortis-healthz-kv-") as kv_dir:
        env = {**os.environ, "PORT": str(port), "FORTIS_HEALTH_PORT": str(health_port),
               "FORTIS_KV_DIR": kv_dir if healthy else os.path.join(kv_dir, "absent")}
        # Keep this process probe independent of services that need a working store.
        env["FORTIS_NODE_SERVICE_OVERRIDES"] = (
            "prices=0,news=0,ai=0,wallet=0,cross-chain=0,stocks=0,dash-payments=0,sandbox=0"
        )
        env.pop("FORTIS_NODE_COUNTRY_CODE", None)
        if country is not None:
            env["FORTIS_NODE_COUNTRY_CODE"] = country
        with subprocess.Popen([binary], env=env, stderr=subprocess.PIPE) as server:
            try:
                for target_port in (port, health_port):
                    for _ in range(100):
                        if server.poll() is not None:
                            raise AssertionError(server.stderr.read().decode())
                        try:
                            status, _, body = exchange(
                                target_port, b"GET /healthz HTTP/1.1\r\nHost: localhost\r\n\r\n"
                            )
                        except ConnectionRefusedError:
                            time.sleep(0.02)
                            continue
                        assert status == (200 if healthy else 503) and json.loads(body) == expected, (
                            target_port, status, body
                        )
                        break
                    else:
                        raise AssertionError(f"Health endpoint did not listen on port {target_port}")
            finally:
                server.terminate()
                server.communicate(timeout=5)


if __name__ == "__main__":
    for input_code, ok, response in (
        (None, True, {"ok": True}),
        ("sg", True, {"ok": True, "countryCode": "SG"}),
        ("ZZ", True, {"ok": True}),
        ("SG", False, {"ok": False, "countryCode": "SG"}),
        (None, False, {"ok": False}),
    ):
        check_health(sys.argv[1], input_code, ok, response)
    print("Health responses passed on the primary and isolated listeners")
