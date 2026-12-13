#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
root="$PWD"
lib="${OPENSSL_ROOT:-$root/../.deps/openssl-3.5.10}"
for target in renew transport worker stream stress; do
  c++ -std=c++20 -Wall -Wextra -Werror -O3 -Iinclude -Itests -I"$lib-build/include" -I"$lib/include" \
    "tests/$target.cpp" "$lib-build/libssl.a" "$lib-build/libcrypto.a" -o "$dir/$target"
done
cd "$dir"
sh "$root/tests/credentials.sh"
./renew
./transport
./worker
./stream
./stress 32
