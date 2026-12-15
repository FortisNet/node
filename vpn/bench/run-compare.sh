#!/bin/sh
set -eu
if test -n "${FW_AEGIS_SOURCE:-}"; then
  test "${FW_COMPARE:-current}" = current || { echo "AEGIS requires the supervised worker" >&2; exit 2; }
  FW_AEGIS_SOURCE=$(cd "$FW_AEGIS_SOURCE" && pwd)
fi
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
script="$PWD/tests/credentials.sh"
(cd "$work" && sh "$script")
for role in client server; do
  mkdir "$work/$role"
  (cd "$work" && cp ca.pem client.pem server.pem "$role.key" "$role/")
done
cp bench/kernel.sh "$work/setup.sh"
docker run --rm --network none --cap-drop ALL --user 65534:65534 \
  -v "$PWD:/lab:ro" -w /lab "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" \
  sh -ec 'g++ -O3 -std=c++20 -Wall -Wextra -Werror -pthread -static -Iinclude -Ibench -Itests bench/compare.cpp -lssl -lcrypto -o /tmp/test; cat /tmp/test' >"$work/compare"
if test "${FW_AEGIS_SOURCE:-}" != ""; then
  # Export only the pinned commit, never a dirty working tree or .git.
  pin=fb173f3ea32e16c1c93c43035804ba6daf3adc59
  test "$(git -C "$FW_AEGIS_SOURCE" rev-parse HEAD)" = "$pin"
  mkdir "$work/aegis"
  git -C "$FW_AEGIS_SOURCE" archive "$pin" >"$work/source.tar"
  tar -xf "$work/source.tar" -C "$work/aegis"
  docker run --rm --network none --cap-drop ALL --user 65534:65534 \
    -v "$PWD:/lab:ro" -v "$work/aegis:/src:ro" -w /lab "${BUILDER:?set BUILDER to the comparison image}" \
    sh -ec 'cmake -S /src -B /tmp/lib -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF >&2
      cmake --build /tmp/lib -j4 >&2
      g++ -O3 -std=c++20 -Wall -Wextra -Werror -pthread -static -ffunction-sections -fdata-sections -Wl,--gc-sections,-s -Iinclude -DFORTISWIRE_FIXED_PROFILES \
        -DFW_AEGIS_LOOPBACK -DFW_REQUIRE_AEGIS -I/src/src/include src/fortiswire.cpp \
        /tmp/lib/libaegis.a -lssl -lcrypto -o /tmp/fw
      cat /tmp/fw' >"$work/fortiswire"
elif test "${FW_COMPARE:-current}" = current; then
  # Use the same automatic record policy as the packaged standalone binary.
  sh stage-aegis.sh "$work"
  docker run --rm --network none --cap-drop ALL --user 65534:65534 \
    -v "$PWD:/lab:ro" -v "$work/aegis:/src:ro" -w /lab "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" \
    sh -ec 'make -s OUT=/tmp/b AEGIS_DIR=/src CXXFLAGS="-O3 -std=c++20 -Wall -Wextra -Werror -pthread -static -ffunction-sections -fdata-sections -Wl,--gc-sections,-s" fortiswire >&2
      /tmp/b/fortiswire --cipher-info >&2
      cat /tmp/b/fortiswire' >"$work/fortiswire"
else
  docker run --rm --network none --cap-drop ALL --user 65534:65534 \
    -v "$PWD:/lab:ro" -w /lab "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" \
    sh -ec 'g++ -O3 -std=c++20 -Wall -Wextra -Werror -pthread -static -ffunction-sections -fdata-sections -Wl,--gc-sections,-s -Iinclude -DFORTISWIRE_FIXED_PROFILES src/fortiswire.cpp -lssl -lcrypto -o /tmp/fw; cat /tmp/fw' >"$work/fortiswire"
fi
if test -n "${FW_MEMORY_REPORT:-}"; then
  echo "worker_bytes,$(wc -c < "$work/fortiswire" | tr -d ' ')" >&2
fi
chmod +x "$work/compare" "$work/fortiswire"
echo mode,trial,case,inner_size,width,packets,inner_bytes,seconds,gbps,vm_cores,idle_cores,net_cores_per_gbps,process_cores,p50_us,p95_us,p99_us,cgroup_before,cgroup_after,available_before,available_after,rss_before,rss_after,lo_tx_bytes
run() {
  docker run --rm --network none --cap-drop ALL --cap-add NET_ADMIN --security-opt no-new-privileges \
    --device /dev/net/tun:/dev/net/tun:rw -e FW_MEMORY_REPORT -e FW_WORKER_PROFILE -e FORTIS_DISPOSABLE_LAB=yes --tmpfs /tmp \
    --sysctl net.ipv4.conf.all.accept_local=1 --sysctl net.ipv4.conf.all.rp_filter=0 \
    --sysctl net.ipv4.conf.default.rp_filter=0 --sysctl net.ipv6.conf.default.disable_ipv6=1 \
    --entrypoint /bin/sh -v "$work:/work:ro" -w /work \
    "${NODE_OS:-fortis-node-os:09efcd24497d-direct-init-provision-state-no-apk-busybox-vm-aarch64}" \
    -ec './compare "$1" "$2" "$3"
         if test "$1" = wireguard; then
           for dev in lab1 lab2; do
             wg show "$dev" transfer | awk '\''$2>1000000 && $3>1000000 {ok=1} END {exit !ok}'\''
           done
         fi' lab "$1" "$2" "$3"
}
case "${1:-all}" in
  all) groups="main sizes equal" ;;
  main|sizes|equal) groups=$1 ;;
  *) exit 2 ;;
esac
for group in $groups; do
  for i in 1 2 3; do
    case $i in
      1) modes="wireguard balanced chacha aes128" ;;
      2) modes="chacha aes128 balanced wireguard" ;;
      3) modes="balanced wireguard aes128 chacha" ;;
    esac
    if test "${FW_COMPARE:-current}" = current; then
      modes="wireguard fortiswire"
      if test "$i" = 2; then modes="fortiswire wireguard"; fi
    fi
    for mode in $modes; do run "$mode" "$i" "$group"; done
  done
done
