#!/bin/sh
# Run from the node checkout with an absolute path to libaegis.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
pin=fb173f3ea32e16c1c93c43035804ba6daf3adc59
test "$(git -C "$FW_AEGIS_SOURCE" rev-parse HEAD)" = "$pin"
git -C "$FW_AEGIS_SOURCE" archive "$pin" >"$d/a.tar"
git archive 3c6df6e3ea6bc28f76af4a1ec0c22fe0cfa335fa vpn >"$d/v.tar"
cd "$d"
mkdir keys aegis
tar xf a.tar -C aegis
tar xf v.tar
(cd keys; sh ../vpn/tests/credentials.sh >&2)
python3 - <<'PY'
from pathlib import Path
p = Path("vpn/bench/scale.cpp")
s = p.read_text().replace("Suite::aes128, mode", "device_suites(), mode")
# Alpine uses musl. Retain smaps_rollup RSS only.
s = s.replace("auto info = mallinfo2();", "").replace("info.uordblks + info.hblkhd", "0")
a = s.index("  auto start = Time::now();")
b = s.index("  for (unsigned i = 0; i < count;", a)
s = s[:a]+'''  Worker<Endpoint> worker(server ? 1 : 2, count);
  auto reserved = memory();
  auto start = Time::now();
  std::vector<Socket> sockets(count);
  std::vector<Handle> handles(count);
'''+s[b:]
a = s.index("  // Fixed order")
b = s.index("  auto sweep", a)
s = s[:a]+'''  auto connected = count;
  if (std::getenv("PARTIAL")) count /= 10;
'''+s[b:]
a = s.index("  if (server)\n    std::printf")
b = s.index("\n}", a)
s = s[:a]+'''  if (server)
    std::printf("%u,%u,%u,%u,%ld,%ld,%ld,%zu,%zu,%zu,%zu,%ld,%ld\\n",
                connected, count, rounds, packet_size, setup, wall, cpu,
                base.rss, reserved.rss, idle.rss, active.rss, samples[(samples.size()-1)/2],
                samples[(samples.size()*99-1)/100]);'''+s[b:]
p.write_text(s)
PY
docker run --rm --network none --cap-drop ALL --security-opt no-new-privileges \
 --ulimit nofile=32768:32768 -v "$d/vpn:/lab:ro" -v "$d/keys:/keys:ro" -v "$d/aegis:/src:ro" \
 -w /keys fortiswire-compare:local sh -ec '
 cmake -S /src -B /tmp/lib -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF >&2
 cmake --build /tmp/lib -j4 >&2
 g++ -O3 -std=c++20 -Wall -Wextra -Werror -pthread -static -I/lab/include -I/lab/tests \
   -DFW_AEGIS_LOOPBACK -DFW_REQUIRE_AEGIS -I/src/src/include /lab/bench/scale.cpp \
   /tmp/lib/libaegis.a -lssl -lcrypto -o /tmp/scale
 echo connected,active,rounds,packet_bytes,setup_us,wall_us,server_cpu_us,base_rss,reserved_rss,idle_rss,active_rss,p50_ns,p99_ns
 for trial in 1 2 3; do
   for n in 100 1000 10000; do
     if test "$trial" = 2; then /tmp/scale "$n" compact; fi
     PARTIAL=1 /tmp/scale "$n" compact
     if test "$trial" != 2; then /tmp/scale "$n" compact; fi
   done
 done'
