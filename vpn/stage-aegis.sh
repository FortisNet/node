#!/bin/sh
# Stage exactly the Node OS libaegis revision for the standalone worker.
set -eu
out=$1
pin=fb173f3ea32e16c1c93c43035804ba6daf3adc59
digest=6b593142ddcbe412dcfdfa108c2ab3d7d62c550607b39441b4304151f32c85cd
mkdir "$out/aegis"
if test -n "${FW_AEGIS_SOURCE:-}"; then
  git -C "$FW_AEGIS_SOURCE" archive "$pin" >"$out/source.tar"
  tar xf "$out/source.tar" -C "$out/aegis"
else
  curl --proto '=https' -fsSL --retry 3 "https://codeload.github.com/aegis-aead/libaegis/tar.gz/$pin" -o "$out/source.tar.gz"
  python3 - "$out/source.tar.gz" "$digest" <<'PY'
import hashlib, pathlib, sys
if hashlib.sha256(pathlib.Path(sys.argv[1]).read_bytes()).hexdigest() != sys.argv[2]:
    raise SystemExit("Unexpected libaegis source hash")
PY
  tar xzf "$out/source.tar.gz" -C "$out/aegis" --strip-components=1
fi
