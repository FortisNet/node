#!/usr/bin/env python3
"""Run a focused check or a disposable browser preview using the Docker toolchain."""

import argparse
from contextlib import contextmanager
import fcntl
import os
import subprocess
import time
from urllib.error import HTTPError, URLError
from urllib.request import urlopen

import verify


AREAS = ("docs", "routes", "runtime", "preview", "browser")


def run(command, **options):
    return subprocess.run(command, check=True, **options)


def inside(area, jobs):
    if area == "docs":
        run(["make", "check-api-docs"], cwd=verify.PROJECT)
        return
    verify.OUTPUT.mkdir(exist_ok=True)
    with (verify.OUTPUT / ".lock").open("w") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as error:
            raise RuntimeError("Another Node verification or focused build is using build-verify/.") from error
        tree = verify.prepare_tree("clang")
        targets = ["build/fortis_node"]
        tests = []
        if area == "routes":
            targets += ["build/fortis_node_operations_test", "build/operations_pages_test"]
            tests = [["./build/operations_pages_test"],
                     ["python3", "tests/operations_routes_test.py", "build/fortis_node_operations_test"]]
        elif area == "runtime":
            targets += ["build/http_reply_unit_test", "build/incoming_https_fixture"]
            tests = [["./build/http_reply_unit_test"],
                     ["python3", "tests/incoming_https_test.py", "build/fortis_node",
                      "--handoff-binary", "build/incoming_https_fixture"]]
        run(verify.make_command("clang", jobs) + targets, cwd=tree)
        for command in tests:
            run(command, cwd=tree)


@contextmanager
def preview(tag, port):
    # The worker uses an isolated data directory in the disposable container.
    # This server never mounts the operator's node database.
    container = run(verify.docker_command() + ["-d", "-p", f"127.0.0.1:{port or ''}:8788",
                    "--dns", "127.0.0.1",
                    "-e", "FORTIS_KV_DIR=/tmp/fortis-preview", tag, "sh", "-ec",
                    'mkdir -p "$FORTIS_KV_DIR"; exec build-verify/clang/build/fortis_node 8788'],
                    cwd=verify.PROJECT, text=True, capture_output=True).stdout.strip()
    try:
        address = run(["docker", "port", container, "8788/tcp"], text=True, capture_output=True).stdout.strip()
        url = f"http://{address}"
        for _ in range(60):
            try:
                with urlopen(url + "/healthz", timeout=2) as response:
                    if response.status == 200:
                        break
            except (URLError, TimeoutError, ConnectionResetError):
                pass
            time.sleep(0.5)
        else:
            raise RuntimeError("Preview did not become healthy.")
        yield container, url
    except Exception:
        subprocess.run(["docker", "logs", "--tail", "50", container], check=False)
        raise
    finally:
        subprocess.run(["docker", "stop", "--time", "5", container], check=False, stdout=subprocess.DEVNULL)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("area", choices=AREAS)
    parser.add_argument("--jobs", type=int, default=min(os.cpu_count() or 2, 8))
    parser.add_argument("--port", type=int, default=0, help="preview port (0 selects a free port)")
    args = parser.parse_args()
    if args.jobs < 1 or not 0 <= args.port <= 65535:
        parser.error("jobs must be positive and port must be between 0 and 65535")
    try:
        if os.environ.get("FORTIS_VERIFY_CONTAINER"):
            inside(args.area, args.jobs)
            return
        tag = verify.verification_image()
        run(verify.docker_command() + [tag, "python3", "scripts/dev_check.py", args.area,
                                       "--jobs", str(args.jobs)])
        if args.area in ("preview", "browser"):
            with preview(tag, args.port) as (container, url):
                print(f"Preview at {url}/news", flush=True)
                if args.area == "preview":
                    run(["docker", "logs", "--follow", container])
                else:
                    try:
                        with urlopen(url + "/api/v1/news/articles", timeout=3) as response:
                            raise RuntimeError(f"Expected a protected read, got {response.status}")
                    except HTTPError as error:
                        with error:
                            if error.code != 401:
                                raise
                    run(["node", "tests/browser_smoke.mjs", url], cwd=verify.PROJECT)
    except KeyboardInterrupt:
        return
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"dev-check: {getattr(error, 'stderr', None) or error}\n")


if __name__ == "__main__":
    main()
