#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
keys=$(mktemp -d)
trap 'rm -rf "$keys"' EXIT
script="$PWD/tests/credentials.sh"
(cd "$keys" && sh "$script")
case "${1:-matrix}" in
  matrix) profiles='raw framing single balanced chacha aes256' ;;
  tcp) profiles=tcp ;;
  *) exit 2 ;;
esac
for profile in $profiles; do
  binary=tun
  case "$profile" in raw|framing) binary=control ;; tcp) binary=tcp ;; esac
  docker run --rm --network none --cap-drop ALL --cap-add NET_ADMIN --security-opt no-new-privileges \
    --device /dev/net/tun:/dev/net/tun:rw -e FORTIS_DISPOSABLE_LAB=yes \
    --sysctl net.ipv4.conf.all.accept_local=1 --sysctl net.ipv4.conf.all.rp_filter=0 \
    --sysctl net.ipv4.conf.default.rp_filter=0 --sysctl net.ipv6.conf.default.disable_ipv6=1 \
    -v "$keys:/keys:ro" -v "$PWD:/lab:ro" -w /lab \
    "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" \
    sh -ec 'make -s OUT=/tmp/b "/tmp/b/$2"; cd /keys; "/tmp/b/$2" "$1"' lab "$profile" "$binary"
done
