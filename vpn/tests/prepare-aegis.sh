#!/bin/sh
# Run only inside a new temporary workspace. Keep this out of production builds.
set -eu
test ! -e src && test ! -e lib || exit 2
git clone -q --depth 1 --branch 0.9.1 https://github.com/aegis-aead/libaegis.git src
test "$(git -C src rev-parse HEAD)" = fb173f3ea32e16c1c93c43035804ba6daf3adc59
if test "${1:-}" = source-only; then exit 0; fi
cmake -S src -B lib -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF
cmake --build lib -j4
