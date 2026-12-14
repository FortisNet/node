#!/bin/sh
# Produce self-contained Linux clients and servers for Node OS staging.
set -eu
test "$#" = 2 || exit 2
case "$1" in
  aarch64) platform=linux/arm64 ;;
  x86_64) platform=linux/amd64 ;;
  *) exit 2 ;;
esac
mkdir "$2"
out=$(cd "$2" && pwd)
cd "$(dirname "$0")/../.."
test -f .deps/openssl-3.5.10.tar.gz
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
  make -sj2 -C /vpn OUT=/tmp/b CPPFLAGS="-I$PWD/include" LDLIBS="-static -L$PWD -lssl -lcrypto" CXXFLAGS="-std=c++20 -O2 -pthread" fortis-link fortiswired
  cp LICENSE.txt /out/OpenSSL-LICENSE.txt
  cd /out
  for file in fortis-link fortiswired; do
    strip -o "$file" /tmp/b/"$file"
    if readelf -l "$file" | grep -q INTERP; then exit 1; fi
  done
  sha256sum fortis-link fortiswired OpenSSL-LICENSE.txt > SHA256SUMS
  sha256sum -c SHA256SUMS'
