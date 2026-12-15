#!/bin/sh
# Build a Linux lab artifact from the data-plane sources alone.
set -eu
test "$#" = 1 || { echo 'expected a new output directory' >&2; exit 2; }
mkdir "$1"
out=$(cd "$1" && pwd)
cd "$(dirname "$0")/.."
archive="$PWD/.deps/openssl-3.5.10.tar.gz"
test -f "$archive" || { echo 'run sh scripts/fetch-openssl.sh first' >&2; exit 2; }
sh scripts/fetch-openssl.sh
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
sh vpn/stage-aegis.sh "$stage"
# Pin OpenSSL build metadata to the upstream source release date.
docker run --rm -e SOURCE_DATE_EPOCH=1796083200 --network none --cap-drop ALL --security-opt no-new-privileges \
  --user "$(id -u):$(id -g)" -v "$archive:/ssl.tgz:ro" -v "$stage/aegis:/aegis:ro" \
  -v "$PWD/vpn/fortiswire:/lab/fortiswire:ro" -v "$PWD/vpn/include:/lab/include:ro" \
  -v "$PWD/vpn/src:/lab/src:ro" -v "$PWD/vpn/Makefile:/lab/Makefile:ro" -v "$out:/out" \
  "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" sh -ec '
  cd /tmp
  tar xzf /ssl.tgz
  cd openssl-3.5.10
  ./Configure no-shared no-module no-dso no-tests no-apps no-docs
  make -sj6 build_libs
  make -s -C /lab AEGIS_DIR=/aegis OUT=/tmp/b CPPFLAGS="-ffunction-sections -fdata-sections -I$PWD/include" LDLIBS="-Wl,--gc-sections -L$PWD -lssl -lcrypto" fortiswire fortis-link fortiswired
  cp /aegis/LICENSE /out/libaegis-LICENSE.txt
  cp LICENSE.txt /out/OpenSSL-LICENSE.txt
  strip -o /out/fortiswire /tmp/b/fortiswire
  strip -o /out/fortis-link /tmp/b/fortis-link
  strip -o /out/fortiswired /tmp/b/fortiswired
  cd /out
  ./fortiswire --version
  readelf -d fortiswire fortis-link fortiswired > /tmp/dynamic
  grep NEEDED /tmp/dynamic > dependencies.txt
  if grep -Eiq "wireguard|libwg|libssl|libcrypto" dependencies.txt; then exit 1; fi
  sha256sum fortiswire fortis-link fortiswired OpenSSL-LICENSE.txt libaegis-LICENSE.txt dependencies.txt > SHA256SUMS
  sha256sum -c SHA256SUMS'
