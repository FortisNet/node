#!/usr/bin/env sh
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
destination="$root/third_party/blst/v0.3.17/build"
if [ -s "$destination/assembly.S" ] &&
   [ -s "$destination/elf/add_mod_256-x86_64.s" ] &&
   [ -s "$destination/mach-o/add_mod_256-x86_64.s" ]; then
  exit 0
fi

temporary=$(mktemp -d)
trap 'rm -rf "$temporary"' EXIT HUP INT TERM
curl -fsSL --retry 2 \
  https://github.com/supranational/blst/archive/refs/tags/v0.3.17.tar.gz \
  -o "$temporary/blst.tar.gz"
python3 - "$temporary/blst.tar.gz" <<'PY'
import hashlib
import pathlib
import sys

expected = 'c3fef37b566b67419703b2bbb648e15176276af9a880c22aa8f5f2e8cecc2e4d'
actual = hashlib.sha256(pathlib.Path(sys.argv[1]).read_bytes()).hexdigest()
if actual != expected:
    raise SystemExit(f'blst archive checksum mismatch: {actual}')
PY
tar -xzf "$temporary/blst.tar.gz" -C "$temporary"
cmp "$temporary/blst-0.3.17/src/server.c" \
    "$root/third_party/blst/v0.3.17/src/server.c"
mkdir -p "$destination"
cp "$temporary/blst-0.3.17/build/assembly.S" "$destination/assembly.S"
cp -R "$temporary/blst-0.3.17/build/elf" "$destination/elf"
cp -R "$temporary/blst-0.3.17/build/mach-o" "$destination/mach-o"
