#!/bin/sh
# Run only in the disposable network namespace created by run-kernel.sh.
set -eu
test "${FORTIS_DISPOSABLE_LAB:-}" = yes
test ! -e /sys/class/net/eth0
umask 077
cd /tmp
for i in 1 2; do
  wg genkey > "$i.key"
  wg pubkey <"$i.key" > "$i.pub"
  ip link add "lab$i" type wireguard
  ip address add "192.0.2.$i/32" dev "lab$i"
  wg set "lab$i" private-key "$i.key" listen-port "$((40000+i))"
  ip link set "lab$i" mtu 1420 up
done
for i in 1 2; do
  j=$((3-i))
  wg set "lab$i" peer "$(cat "$j.pub")" allowed-ips "192.0.2.$j/32" endpoint "127.0.0.1:$((40000+j))"
  ip route add "192.0.2.$j/32" dev "lab$i"
done
if test "${1:-}" = setup-only; then exit 0; fi
/work/kernel
for i in 1 2; do
  # Confirm data went through each WireGuard peer, with no key output.
  wg show "lab$i" transfer | awk '{print "peer",NR,"rx",$2,"tx",$3 >"/dev/stderr";if ($2<1000 || $3<1000) exit 1}'
done
