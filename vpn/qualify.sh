#!/bin/sh
# Offline lab checks. This script never promotes an artifact.
set -eu
test "$#" -le 1 || { echo "usage: sh vpn/qualify.sh [new-paired.csv]" >&2; exit 2; }
if test "$#" = 1; then
  test -s "$1" || { echo "Missing paired measurements" >&2; exit 2; }
  samples="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
else
  samples=docs/benchmarks/handover/isolated-repeat.csv
fi
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cmake -S vpn/fortiswire -B "$tmp/core" -DCMAKE_BUILD_TYPE=Release
cmake --build "$tmp/core"
ctest --test-dir "$tmp/core" --output-on-failure
cmake --install "$tmp/core" --prefix "$tmp/stage"
python3 -B scripts/generate_api_docs.py --check
make build/fortis_node
python3 -B tests/retired_routes_test.py
python3 -B vpn/tests/compare_report_test.py
python3 -B -m unittest discover -s vpn/bench -p 'test*report.py'
for matrix in worker/paired shared/paired shared/paired2 point/paired pool/paired pool/fixed hardware/paired hardware/repeat duplex/paired duplex/repeat handover/paired handover/repeat handover/isolated handover/isolated-repeat; do
  python3 -B vpn/bench/segment_report.py "docs/benchmarks/$matrix.csv" > "$tmp/paired.md"
  cmp "$tmp/paired.md" "docs/benchmarks/$matrix.md"
done
python3 -B vpn/bench/compare_report.py < docs/benchmarks/worker/raw.csv > "$tmp/median.csv"
cmp "$tmp/median.csv" docs/benchmarks/worker/median.csv
for mode in test asan fuzz; do sh vpn/lab.sh "$mode"; done
test -f .deps/openssl-3.5.10.tar.gz
sh vpn/build-fortiswire.sh "$tmp/package"
FW_BATCH_TEST=auto sh vpn/tests/fortiswire.sh "$tmp/package"
sh vpn/point/pressure-test.sh "$tmp/package/fortis-link"
# Do not inherit shortened sampling paths or optional profiles from a benchmark shell.
export FW_ROAM_TEST=0 FW_MANAGED_TEST=0 FW_STALL_TEST=0
export FW_CAPACITY_TEST=0 FW_SAMPLE_POOL=0 FW_CHURN_TEST=0 FW_SHARED_GATEWAY=no FW_DUAL_TEST=0 FW_POOL_TEST=0
for pool in 0 1; do
  FW_POOL_TEST=$pool FW_FLUTTER_TEST=0 sh vpn/point/linux-test.sh "$tmp/package/fortis-link"
done
FW_STALL_TEST=1 FW_POOL_TEST=1 FW_SHARED_GATEWAY=yes FW_FLUTTER_TEST=0 sh vpn/point/linux-test.sh "$tmp/package/fortis-link"
for paths in 0 1 dynamic; do
  FW_ROAM_TEST=$paths FW_MANAGED_TEST=1 FW_POOL_TEST=1 FW_SHARED_GATEWAY=yes FW_FLUTTER_TEST=0 \
    sh vpn/point/linux-test.sh "$tmp/package/fortis-link"
done
FW_CAPACITY_TEST=1 FW_SHARED_GATEWAY=yes sh vpn/point/linux-test.sh "$tmp/package/fortis-link"
FW_DUAL_TEST=1 FW_SHARED_GATEWAY=yes sh vpn/point/linux-test.sh "$tmp/package/fortis-link"
cat "$tmp/package/SHA256SUMS"
if test "$#" = 0; then
  grep '  fortiswire$' "$tmp/package/SHA256SUMS" > "$tmp/worker.sha256"
  if ! cmp "$tmp/worker.sha256" docs/benchmarks/handover/worker.sha256; then
    echo "Worker changed. Supply a new paired CSV for this build." >&2
    exit 1
  fi
fi
if test "$#" = 0; then python3 -B vpn/bench/guard_mixed.py docs/benchmarks/handover/isolated.csv; fi
echo "Local correctness checks passed. Evaluating mixed throughput in $samples"
python3 -B vpn/bench/guard_mixed.py "$samples"
echo "External review and deployment qualification remain open."
