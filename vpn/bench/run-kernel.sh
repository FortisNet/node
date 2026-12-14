#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp bench/kernel.sh "$work/"
docker run --rm --network none --cap-drop ALL --user 65534:65534 \
  -v "$PWD:/lab:ro" -w /lab "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" \
  sh -ec 'g++ -O3 -std=c++20 -Wall -Wextra -Werror -static -Iinclude -Ibench bench/kernel.cpp -o /tmp/kernel; cat /tmp/kernel' >"$work/kernel"
chmod +x "$work/kernel"
# Both the links and sysctls are private to this container. No host network, device or socket mounts.
docker run --rm --network none --cap-drop ALL --cap-add NET_ADMIN --security-opt no-new-privileges \
  -e FORTIS_DISPOSABLE_LAB=yes --tmpfs /tmp --sysctl net.ipv4.conf.all.accept_local=1 \
  --sysctl net.ipv4.conf.default.rp_filter=0 --sysctl net.ipv4.conf.all.rp_filter=0 \
  --entrypoint /bin/sh -v "$work:/work:ro" \
  "${NODE_OS:-fortis-node-os:09efcd24497d-direct-init-provision-state-no-apk-busybox-vm-aarch64}" /work/kernel.sh
