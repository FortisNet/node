#!/bin/sh
# Run from the Node checkout. Emit a new CSV on stdout.
set -eu
: "${FW_AEGIS_SOURCE:?path to pinned libaegis checkout}"
export BUILDER=fortiswire-compare:local NODE_OS=fortiswire-compare:local
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
git archive 3c6df6e3ea6bc28f76af4a1ec0c22fe0cfa335fa vpn > "$d/src.tar"
tar xf "$d/src.tar" -C "$d"
cd "$d/vpn"
python3 - <<'PY'
from pathlib import Path
p = Path('bench/compare.cpp')
s = p.read_text()
a = s.index('  if (!strcmp(argv[3], "main"))')
p.write_text(s[:a]+'  run_case(argv[1], trial, base, noise, g, out, std::stoi(argv[3]), 64, "burst");\n}\n')
p = Path('bench/run-compare.sh')
s = p.read_text().split('case "${1:-all}"')[0]
start = s.index('if test "${FW_AEGIS_SOURCE:-}" != ""; then')
end = s.index('if test -n "${FW_MEMORY_REPORT:-}"')
build = s[start:end]
s = s[:end]+'''mv "$work/fortiswire" "$work/packed"
sed -i.bak 's/{route, deadline, balanced}/{route, deadline, single}/' src/fortiswire.cpp
rm -r "$work/aegis"
'''+build+s[end:]
s = s.replace('chmod +x "$work/compare"', 'chmod +x "$work/packed" "$work/compare"')
p.write_text(s+'''
mv "$work/fortiswire" "$work/single"
for trial in 1 2 3; do
  case $trial in
    1) order="wireguard single packed" ;;
    2) order="single packed wireguard" ;;
    3) order="packed wireguard single" ;;
  esac
  for size in 0 64 128 256 512 1024 1400; do
    for mode in $order; do
      if test "$mode" = wireguard; then
        run wireguard "$trial" "$size"
      else
        cp "$work/$mode" "$work/fortiswire"
        run fortiswire "$trial" "$size" > "$work/row"
        sed "s/^fortiswire,/$mode,/" "$work/row"
      fi
    done
  done
done
''')
PY
sh bench/run-compare.sh
