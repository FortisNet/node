#!/bin/sh
# Offline Linux microbenchmark. Use a native CPU for the measurements.
set -eu
test "$#" = 2 || { echo "usage: build-crypto.sh ARCH NEW_DIRECTORY" >&2; exit 2; }
case "$1" in
  aarch64) platform=linux/arm64 ;;
  x86_64) platform=linux/amd64 ;;
  *) exit 2 ;;
esac
mkdir "$2"
out=$(cd "$2" && pwd)
cd "$(dirname "$0")/../.."
test -s .deps/openssl-3.5.10.tar.gz
sh scripts/fetch-openssl.sh
docker run --rm --network none --platform "$platform" --cap-drop ALL --security-opt no-new-privileges \
  --user "$(id -u):$(id -g)" -e SOURCE_DATE_EPOCH=1796083200 \
  -v "$PWD/.deps/openssl-3.5.10.tar.gz:/ssl.tgz:ro" -v "$PWD/vpn:/vpn:ro" -v "$out:/out" \
  "fortis-node-native-build:local-$1" sh -ec '
  cd /tmp
  tar xzf /ssl.tgz
  cd openssl-3.5.10
  ./Configure no-shared no-module no-dso no-tests no-apps no-docs
  make -sj4 build_libs
  g++ -std=c++20 -O3 -Wall -Wextra -Werror -static -pthread -I/vpn/include -Iinclude \
    /vpn/bench/crypto.cpp libcrypto.a -o /tmp/crypto
  strip -o /out/crypto /tmp/crypto
  cp LICENSE.txt /out/OpenSSL-LICENSE.txt
  cd /out
  sha256sum crypto OpenSSL-LICENSE.txt > SHA256SUMS'
