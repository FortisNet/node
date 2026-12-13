#!/bin/sh
# Linux, isolated Docker network, pinned static OpenSSL. Run from any directory.
set -eu
test "$#" = 1 || { echo 'expected a new results directory' >&2; exit 2; }
mkdir "$1"
out=$(cd "$1" && pwd)
cd "$(dirname "$0")/../.."
archive="$PWD/.deps/openssl-3.5.10.tar.gz"
test -f "$archive" || { echo 'run sh scripts/fetch-openssl.sh first' >&2; exit 2; }
sh scripts/fetch-openssl.sh
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
script="$PWD/vpn/tests/credentials.sh"
(cd "$tmp" && sh "$script")
docker run --rm --network none --cap-drop ALL --security-opt no-new-privileges \
  --user "$(id -u):$(id -g)" --ulimit nofile=32768:32768 \
  -v "$PWD/vpn:/lab:ro" -v "$archive:/ssl.tgz:ro" -v "$tmp:/keys:ro" \
  "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" sh -ec '
  cd /tmp
  tar xzf /ssl.tgz
  cd openssl-3.5.10
  ./Configure no-shared no-module no-dso no-tests no-apps no-docs >&2
  make -sj6 build_libs >&2
  make -s -C /lab OUT=/tmp/b CPPFLAGS="-Iinclude -Itests -I$PWD/include" LDLIBS="-L$PWD -lssl -lcrypto" \
    /tmp/b/transport /tmp/b/worker /tmp/b/scale
  cd /keys
  /tmp/b/transport >&2
  /tmp/b/worker >&2
  echo mode,peers,rounds,packet_bytes,setup_us,wall_us,server_cpu_us,base_rss,idle_rss,active_rss,base_heap,idle_heap,active_heap,base_kernel,idle_kernel,active_kernel,p50_ns,p99_ns
  for trial in 1 2 3; do
    modes="library compact"
    if test "$trial" = 2; then modes="compact library"; fi
    for n in 100 1000 10000; do
      for mode in $modes; do /tmp/b/scale "$n" "$mode"; done
    done
  done' > "$out/scale.csv"
python3 vpn/bench/scale_report.py "$out/scale.csv" > "$out/summary.md"
