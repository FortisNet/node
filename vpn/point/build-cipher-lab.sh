#!/bin/sh
# Two disposable staging servers. No changes to installed clients or providers.
set -eu
test "$#" = 1 || { echo "usage: build-cipher-lab.sh NEW_DIRECTORY" >&2; exit 2; }
arch=${FW_LAB_ARCH:-x86_64}
case "$arch" in
  x86_64) platform=linux/amd64 ;;
  aarch64) platform=linux/arm64 ;;
  *) exit 2 ;;
esac
mkdir "$1"
out=$(cd "$1" && pwd)
cd "$(dirname "$0")/../.."
test -f .deps/openssl-3.5.10.tar.gz
sh scripts/fetch-openssl.sh
docker run --rm --network none --platform "$platform" --cap-drop ALL --security-opt no-new-privileges \
  --user "$(id -u):$(id -g)" -e SOURCE_DATE_EPOCH=1796083200 \
  -v "$PWD/.deps/openssl-3.5.10.tar.gz:/ssl.tgz:ro" -v "$PWD/vpn:/vpn:ro" -v "$out:/out" \
  "fortis-node-native-build:local-$arch" sh -ec '
cd /tmp; tar xzf /ssl.tgz; cd openssl-3.5.10
./Configure no-shared no-module no-dso no-tests no-apps no-docs
make -sj4 build_libs
for mode in auto chacha; do
 mkdir /tmp/$mode /out/$mode
 sed "/require(ep.authorized_peer(\*pinned)/a\\  if (server) std::fprintf(stderr, \"Authenticated suite %s\\\\n\", ep.negotiated_suite().data());" /vpn/include/point_worker.hpp >/tmp/$mode/point_worker.hpp
 sed "/require(ep.authorized_peer(pin)/a\\  std::fprintf(stderr, \"Authenticated suite %s\\\\n\", ep.negotiated_suite().data());" /vpn/include/shared_gateway.hpp >/tmp/$mode/shared_gateway.hpp
 for header in /tmp/$mode/point_worker.hpp /tmp/$mode/shared_gateway.hpp; do
   if test "$mode" = chacha; then
     sed -i "s/device_suites(), BufferMode::compact/Suite::chacha, BufferMode::compact/" "$header"
     grep Suite::chacha "$header"
   fi
   grep "Authenticated suite" "$header"
 done
 g++ -std=c++20 -O2 -pthread -static -I/tmp/$mode -I/vpn/include -Iinclude /vpn/src/fortiswired.cpp -L. -lssl -lcrypto -o /tmp/$mode/fortiswired
 strip -o /out/$mode/fortiswired /tmp/$mode/fortiswired
 cp LICENSE.txt /out/$mode/OpenSSL-LICENSE.txt
 (cd /out/$mode; sha256sum fortiswired OpenSSL-LICENSE.txt >SHA256SUMS; sha256sum -c SHA256SUMS)
done'
