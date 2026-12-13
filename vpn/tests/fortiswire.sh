#!/bin/sh
set -eu
case $# in
  0) set -- ;;
  1) package=$(cd "$1" && pwd); test -f "$package/fortiswire"
     set -- -v "$package:/package:ro" ;;
  *) exit 2 ;;
esac
cd "$(dirname "$0")/.."
keys=$(mktemp -d)
trap 'rm -rf "$keys"' EXIT
script="$PWD/tests/credentials.sh"
(cd "$keys" && sh "$script")
docker run --rm --network none "$@" --cap-drop ALL --cap-add NET_ADMIN --security-opt no-new-privileges \
  --device /dev/net/tun:/dev/net/tun:rw -e FORTIS_DISPOSABLE_LAB=yes \
  --sysctl net.ipv4.conf.all.accept_local=1 --sysctl net.ipv4.conf.all.rp_filter=0 \
  --sysctl net.ipv4.conf.default.rp_filter=0 --sysctl net.ipv6.conf.default.disable_ipv6=1 \
  -v "$keys:/keys:ro" -v "$PWD:/lab:ro" -w /lab \
  "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" sh -ec '
  make -s OUT=/tmp/b /tmp/b/supervisor
  if test -d /package; then
    (cd /package && sha256sum -c SHA256SUMS)
    cp /package/fortiswire /tmp/b/
  else
    make -s OUT=/tmp/b fortiswire
  fi
  cd /tmp/b
  ./fortiswire --version
  mkdir client server
  for role in client server; do
    cp /keys/ca.pem /keys/client.pem /keys/server.pem "/keys/$role.key" "$role/"
  done
  ./supervisor normal
  cp /keys/alternate.pem server/client.pem
  ./supervisor mismatch'
