#!/bin/sh
set -eu
binary=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
shift
cd "$(dirname "$0")/.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
root=$PWD
(cd "$dir"; sh "$root/tests/credentials.sh")
docker run --rm --network none --cap-drop ALL --security-opt no-new-privileges \
  --user "$(id -u):$(id -g)" -v "$binary:/worker:ro" -v "$PWD:/lab:ro" -v "$dir:/keys:ro" -w /keys \
  "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" python3 -B /lab/point/pressure_check.py /worker "$@"
