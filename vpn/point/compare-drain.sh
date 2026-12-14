#!/bin/sh
# Compare the point worker against the revision before bounded TUN draining.
set -eu
test "$#" = 1 || exit 2
mkdir "$1"
out=$(cd "$1" && pwd)
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git archive 17db2fc125b83f8f866913cfeb00e2d39669426c vpn >"$tmp/base.tar"
root=$PWD
(cd "$tmp"; sh "$root/vpn/tests/credentials.sh")
docker run --rm --network none --cap-drop ALL --user "$(id -u):$(id -g)" \
  -v "$PWD/vpn:/lab:ro" -v "$tmp:/keys:ro" -v "$out:/out" -w /tmp \
  "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" sh -ec '
  tar xf /keys/base.tar
  make -s -C /tmp/vpn OUT=/tmp/old fortis-link
  make -s -C /lab OUT=/tmp/new fortis-link
  cd /keys
  set -- before /tmp/old/fortis-link after /tmp/new/fortis-link
  python3 -B /lab/point/memory_check.py "$@" >/out/duplex.csv
  python3 -B /lab/point/memory_check.py --burst "$@" >/out/burst.csv'
