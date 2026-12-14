#!/bin/sh
set -eu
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
docker run --rm --network none --cap-drop ALL --user 65534:65534 \
  -v "$PWD:/lab:ro" -w /lab "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" \
  sh -ec 'g++ -O3 -std=c++20 -Wall -Wextra -Werror -pthread -static -Iinclude -DFORTISWIRE_FIXED_PROFILES src/fortiswire.cpp -lssl -lcrypto -o /tmp/fw; cat /tmp/fw' >"$work/fortiswire"
chmod +x "$work/compare" "$work/fortiswire"
echo mode,trial,case,inner_size,width,packets,inner_bytes,seconds,gbps,vm_cores,idle_cores,net_cores_per_gbps,process_cores,p50_us,p95_us,p99_us,cgroup_before,cgroup_after,available_before,available_after,rss_before,rss_after,lo_tx_bytes
run() {
  docker run --rm --network none --cap-drop ALL --cap-add NET_ADMIN --security-opt no-new-privileges \
    --device /dev/net/tun:/dev/net/tun:rw -e FORTIS_DISPOSABLE_LAB=yes --tmpfs /tmp \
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
