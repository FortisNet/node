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
if test -z "${package:-}"; then
  sh stage-aegis.sh "$keys"
fi
script="$PWD/tests/credentials.sh"
(cd "$keys" && sh "$script")
docker run -e FW_BATCH_TEST="${FW_BATCH_TEST:-0}" -e FW_QUEUE_RUN="${FW_QUEUE_RUN:-0}" --rm --network none "$@" --cap-drop ALL --cap-add NET_ADMIN --security-opt no-new-privileges \
  --device /dev/net/tun:/dev/net/tun:rw -e FORTIS_DISPOSABLE_LAB=yes \
  --sysctl net.ipv4.conf.all.accept_local=1 --sysctl net.ipv4.conf.all.rp_filter=0 \
  --sysctl net.ipv4.conf.default.rp_filter=0 --sysctl net.ipv6.conf.default.disable_ipv6=1 \
  -v "$keys:/keys:ro" -v "$PWD:/lab:ro" -w /lab \
  "${BUILDER:-fortis-kernel-toolchain-qualification:20261202}" sh -ec '
  make -s OUT=/tmp/b /tmp/b/supervisor
  if test -d /package; then
    (cd /package && sha256sum -c SHA256SUMS >&2)
    cp /package/fortiswire /tmp/b/
  else
    make -s OUT=/tmp/b AEGIS_DIR=/keys/aegis fortiswire
  fi
  cd /tmp/b
  ./fortiswire --version >&2
  ./fortiswire --cipher-info >cipher-info
  grep -E "^preferred_record=(AEGIS-128L|DTLS)$" cipher-info >&2
  mkdir client server
  for role in client server; do
    cp /keys/ca.pem /keys/client.pem /keys/server.pem "/keys/$role.key" "$role/"
  done
  if test "$FW_QUEUE_RUN" = segments || test "$FW_QUEUE_RUN" = adaptive; then
    make -s -C /lab OUT=/tmp/b /tmp/b/queues
    echo "$FW_QUEUE_RUN",fixed_size,trial,queues,pinned,batch,width,flows,rounds,bytes,wall_ns,worker_ns,generator_ns,pss_bytes,p50_ns,p99_ns,max_lane_ns
    for trial in 1 2 3; do
      modes="reference $FW_QUEUE_RUN"
      if test "$trial" = 2; then modes="$FW_QUEUE_RUN reference"; fi
      for queues in 1 2; do
        for mode in $modes; do ./queues "$queues" auto "$trial" "$mode"; done
      done
    done
    exit 0
  fi
  if test "$FW_QUEUE_RUN" = 1; then
    make -s -C /lab OUT=/tmp/b /tmp/b/queues
    echo trial,queues,pinned,batch,width,flows,rounds,bytes,wall_ns,worker_ns,generator_ns,pss_bytes,p50_ns,p99_ns,max_lane_ns
    for trial in 1 2 3; do
      cases="1:auto 1:pinned 2:auto 2:pinned 3:auto 3:pinned"
      if test "$trial" = 2; then cases="3:pinned 3:auto 2:pinned 2:auto 1:pinned 1:auto"; fi
      modes="normal batch"
      for item in $cases; do
        for mode in $modes; do ./queues "${item%:*}" "${item#*:}" "$trial" "$mode"; done
        if test "$modes" = "normal batch"; then modes="batch normal"; else modes="normal batch"; fi
      done
    done
    exit 0
  fi
  ./supervisor normal
  make -s -C /lab OUT=/tmp/b /tmp/b/group
  ./group
  if test -x /package/fortis-link; then
    make -s -C /lab OUT=/tmp/b /tmp/b/point_guest
    cp /package/fortis-link /package/fortiswired .
    ./point_guest
  fi
  cp /keys/alternate.pem server/client.pem
  ./supervisor mismatch'
