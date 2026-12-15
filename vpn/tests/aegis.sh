#!/bin/sh
# Test-only dependency. Build from a clean pinned source in private temporary storage.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
sh "$root/tests/prepare-aegis.sh"
sh "$root/tests/credentials.sh"
for target in transport aegis required; do
  source=$target
  set --
  if test "$target" != transport; then
    source=aegis
    set -- -DFW_AEGIS_LOOPBACK -Isrc/src/include lib/libaegis.a
    if test "$target" = required; then set -- -DFW_REQUIRE_AEGIS "$@"; fi
  fi
  c++ -std=c++20 -O2 -Wall -Wextra -Werror -I"$root/include" "$root/tests/$source.cpp" "$@" \
    $(pkg-config --cflags --libs openssl) -o "$target"
  "./$target"
done
# libsodium is a test dependency only. Explicit requests must fail if missing.
if test "${FW_DIFFERENTIAL:-no}" = yes; then
  c++ -std=c++20 -O2 -Wall -Wextra -Werror -I"$root/include" -Isrc/src/include \
    "$root/tests/aegis_differential.cpp" lib/libaegis.a $(pkg-config --cflags --libs libsodium) -o differential
  ./differential
fi
