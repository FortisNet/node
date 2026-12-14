#!/bin/sh
# Compare against the last point worker before in-place framing, on Linux ARM64.
set -eu
test "$#" = 1 || { echo "usage: run-memory.sh NEW_RESULTS_DIR" >&2; exit 2; }
mkdir "$1"
out=$(cd "$1" && pwd)
cd "$(dirname "$0")/../.."
test -s .deps/openssl-3.5.10.tar.gz
sh scripts/fetch-openssl.sh
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git archive fd6fce5 vpn > "$tmp/base.tar"
script="$PWD/vpn/tests/credentials.sh"
(cd "$tmp" && sh "$script")
docker run --rm --network none --cap-drop ALL --security-opt no-new-privileges \
  -e POINT_TEST_CPU="${POINT_TEST_CPU:-}" --user "$(id -u):$(id -g)" -v "$tmp:/keys:ro" -v "$PWD/vpn:/lab:ro" \
  -v "$PWD/.deps/openssl-3.5.10.tar.gz:/ssl.tgz:ro" -v "$out:/out" \
  "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" sh -ec '
  test "$(uname -m)" = aarch64
  cd /tmp
  tar xf /keys/base.tar
  tar xzf /ssl.tgz
  cd openssl-3.5.10
  ./Configure no-shared no-module no-dso no-tests no-apps no-docs
  make -sj6 build_libs
  for build in before after chacha; do
    src=/lab
    if test "$build" = before; then src=/tmp/vpn; fi
    mkdir "/tmp/$build"
    if test "$build" != before; then
      # Test-only header override in the disposable container.
      suite=aes128
      if test "$build" = chacha; then suite=chacha; fi
      sed "s/device_suites(), BufferMode::compact/Suite::$suite, BufferMode::compact/" \
        /lab/include/point_worker.hpp >"/tmp/$build/point_worker.hpp"
      grep -q "Suite::$suite, BufferMode::compact" "/tmp/$build/point_worker.hpp"
    fi
    g++ -O3 -std=c++20 -Wall -Wextra -Werror -pthread -fstack-usage \
      -I/tmp/$build -I"$src/include" -Iinclude "$src/src/link.cpp" -L. -lssl -lcrypto -o "/tmp/$build/fortis-link"
  done
  cd /keys
  check=/lab/point/memory_check.py
  python3 -B "$check" before /tmp/before/fortis-link after /tmp/after/fortis-link >/out/memory.csv
  python3 -B "$check" aes128 /tmp/after/fortis-link chacha /tmp/chacha/fortis-link >/out/native.csv
  OPENSSL_armcap=1 python3 -B "$check" aes128 /tmp/after/fortis-link chacha /tmp/chacha/fortis-link >/out/neon.csv
  if test -n "$POINT_TEST_CPU"; then
    taskset -c "$POINT_TEST_CPU" python3 -B "$check" before /tmp/before/fortis-link after /tmp/after/fortis-link >/out/pinned.csv
  fi'
