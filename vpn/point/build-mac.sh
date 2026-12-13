#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
lib="$PWD/../.deps/openssl-3.5.10"
make OUT="${1:-build}" CPPFLAGS="-I$lib-build/include -I$lib/include" \
  LDLIBS="$lib-build/libssl.a $lib-build/libcrypto.a" fortis-link
