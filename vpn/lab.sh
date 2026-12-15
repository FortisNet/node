#!/bin/sh
# Reproducible loopback tests, without elevated capabilities or external network access.
set -eu
cd "$(dirname "$0")"
mode=${1:-test}
case "$mode" in
  test|renewal|asan|tsan|stress|segments|engine|dispatch|churn) ;;
  bench) test -n "${2:-}" || { echo "provide a new output directory" >&2; exit 2; }
         mkdir "$2"; output=$(cd "$2" && pwd) ;;
  fuzz) exec docker run --rm --network none --cap-drop ALL --user 65534:65534 \
      -v "$PWD:/lab:ro" -w /lab "${SANITIZER:-fortis-node-develop-sanitize:ubuntu26}" make OUT=/tmp/b fuzz ;;
  *) echo "usage: sh lab.sh test|renewal|asan|tsan|stress|segments|engine|dispatch|churn|fuzz|bench [new-directory]" >&2; exit 2 ;;
esac
keys=$(mktemp -d)
trap 'rm -rf "$keys"' EXIT
script="$PWD/tests/credentials.sh"
(cd "$keys" && sh "$script")
run() {
  docker run --rm --network none --cap-drop ALL --security-opt no-new-privileges \
    --user "$(id -u):$(id -g)" -v "$PWD:/lab:ro" -v "$keys:/keys:ro" -w /lab \
    "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" sh -ec "$1"
}
case "$mode" in
  renewal)
    run 'make -s OUT=/tmp/b /tmp/b/mobile; cd /keys; FW_LONG_RENEWAL=1 /tmp/b/mobile' ;;
  test|asan)
    flags=""
    if test "$mode" = asan; then
      flags='-std=c++20 -O1 -g -pthread -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer'
    fi
    run "make -sj4 OUT=/tmp/b ${flags:+CXXFLAGS=\"$flags\"} all; cd /keys; /tmp/b/segmented; /tmp/b/unit; /tmp/b/receiver; /tmp/b/renew; /tmp/b/worker; /tmp/b/transport; /tmp/b/roaming; /tmp/b/mobile; /tmp/b/stream; /tmp/b/stress" ;;
  tsan)
    run 'make -s OUT=/tmp/b CXXFLAGS="-std=c++20 -O1 -g -pthread -fsanitize=thread -fno-omit-frame-pointer" /tmp/b/stress /tmp/b/receiver
         cd /keys; for i in 1 2 3; do /tmp/b/receiver; /tmp/b/stress 32; done' ;;
  segments)
    run 'make -s OUT=/tmp/b /tmp/b/segments; cd /keys; /tmp/b/segments' ;;
  engine)
    run 'ulimit -n 32768
         make -s OUT=/tmp/b /tmp/b/engine; cd /keys
         for peers in 100 1000 10000; do /tmp/b/engine "$peers"; done' ;;
  dispatch)
    run 'make -s OUT=/tmp/b /tmp/b/dispatch; cd /keys
         echo mode,peers,active,rounds,receive_cpu_ns
         for mode in poll epoll epoll poll poll epoll; do /tmp/b/dispatch "$mode"; done' ;;
  churn)
    run 'make -s OUT=/tmp/b /tmp/b/churn; cd /keys
         echo peers,idle_s,renewals,delivered,base_fds,live_fds,final_fds,initial_peak_kib,final_peak_kib
         for i in 1 2 3; do /tmp/b/churn; done' ;;
  stress)
    run 'make -s OUT=/tmp/b /tmp/b/stress; cd /keys; /tmp/b/stress 20000' ;;
  bench)
    for name in baseline batch crypto tunnel privacy; do
      run "make -s OUT=/tmp/b /tmp/b/$name; cd /keys; /tmp/b/$name" > "$output/$name.csv"
    done
    python3 bench/classify.py < "$output/privacy.csv" > "$output/privacy.json"
    run 'make -s OUT=/tmp/b /tmp/b/memory; cd /keys
         echo phase,count,slot_bytes_or_total_us,base_rss_bytes,rss_bytes
         for trial in 1 2 3; do for n in 1 10 100 1000 10000 100000; do /tmp/b/memory "$n"; done; done' > "$output/memory.csv" ;;
esac
