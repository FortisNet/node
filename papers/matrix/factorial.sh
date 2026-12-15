#!/bin/sh
# Run in the Node checkout. Operates only on a pinned temporary export.
set -eu
export BUILDER=fortiswire-compare:local NODE_OS=fortiswire-compare:local
pin=fb173f3ea32e16c1c93c43035804ba6daf3adc59
test "$(git -C "$FW_AEGIS_SOURCE" rev-parse HEAD)" = "$pin"
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
git archive 3c6df6e3ea6bc28f76af4a1ec0c22fe0cfa335fa vpn >"$d/lab.tar"
git -C "$FW_AEGIS_SOURCE" archive "$pin" >"$d/lib.tar"
cd "$d"
tar xf lab.tar
mkdir lib
tar xf lib.tar -C lib
cd vpn
python3 - <<'PY'
from pathlib import Path
p = Path("src/fortiswire.cpp")
s = p.read_text().replace("const bool via_bio = ep->uses_datagram_bio();", '''
  require(ep->negotiated_suite() == "ECDHE-ECDSA-AES128-GCM-SHA256", "handshake suite");
#ifdef FW_REQUIRE_AEGIS
  require(ep->data_suite() == "AEGIS-128L", "direct suite");
#else
  require(ep->data_suite() == "ECDHE-ECDSA-AES128-GCM-SHA256", "DTLS suite");
#endif
  const bool via_bio = false; // Disable optional segmentation for both profiles.
''')
assert s.count("direct suite") == s.count("{route, deadline, balanced}") == 1
p.write_text(s)
p.with_name("one.cpp").write_text(s.replace("{route, deadline, balanced}", "{route, deadline, single}"))
p = Path("bench/compare.cpp")
s = p.read_text()
p.write_text(s[:s.index('  if (!strcmp(argv[3], "main"))')] +
             '  run_case(argv[1], trial, base, noise, g, out, 0, 64, "burst");\n}\n')
s = Path("bench/run-compare.sh").read_text()
a = s.index('if test "', s.index('>"$work/compare"'))
b = s.index('echo mode,trial')
c = s.index('case "', b)
Path("bench/factors.sh").write_text(s[:a] + '''
for mode in aes1 aes4 aegis1 aegis4; do
  docker run --rm --network none --cap-drop ALL --user 65534:65534 -v "$PWD:/lab:ro" -v "$PWD/../lib:/src:ro" -w /lab "$BUILDER" sh -ec '
    unit=src/fortiswire.cpp
    case "$1" in *1) unit=src/one.cpp;; esac
    flags=""
    lib=""
    case "$1" in
      aegis*)
        cmake -S /src -B /tmp/lib -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF >&2
        cmake --build /tmp/lib -j4 >&2
        flags="-DFW_AEGIS_LOOPBACK -DFW_REQUIRE_AEGIS -I/src/src/include"
        lib=/tmp/lib/libaegis.a ;;
    esac
    g++ -O3 -std=c++20 -Wall -Wextra -Werror -pthread -static -ffunction-sections -fdata-sections -Wl,--gc-sections,-s -Iinclude -DFORTISWIRE_FIXED_PROFILES $flags "$unit" $lib -lssl -lcrypto -o /tmp/fw
    cat /tmp/fw' sh "$mode" >"$work/$mode"
  chmod +x "$work/$mode"
done
chmod +x "$work/compare"
''' + s[b:c] + '''
for block in 1 2 3 4; do
  case $block in
    1) order="aes1 aes4 aegis4 aegis1" ;;
    2) order="aes4 aegis1 aes1 aegis4" ;;
    3) order="aegis1 aegis4 aes4 aes1" ;;
    4) order="aegis4 aes1 aegis1 aes4" ;;
  esac
  for mode in $order; do
    cp "$work/$mode" "$work/fortiswire"
    run fortiswire "$block" main >"$work/row"
    sed "s/^fortiswire,/$mode,/" "$work/row"
  done
done
''')
PY
sh bench/factors.sh
