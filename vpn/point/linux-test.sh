#!/bin/sh
# No published ports, host routing changes or shared network namespace.
set -eu
test "$#" -le 1 || exit 2
if test "$#" = 1; then binary=$(cd "$(dirname "$1")" && pwd)/$(basename "$1"); fi
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
network=fw-point-$(basename "$tmp" | tr . -)
image=${BUILDER:-fortis-kernel-toolchain-qualification:20261202}
a=
b=
c=
created=
alternate_path=
unknown_path=
cleanup() {
  if test -n "$alternate_path"; then docker rm -f "$alternate_path" >/dev/null || true; fi
  if test -n "$unknown_path"; then docker rm -f "$unknown_path" >/dev/null || true; fi
  if test -n "$a"; then docker rm -f "$a" >/dev/null || true; fi
  if test -n "$b"; then docker rm -f "$b" >/dev/null || true; fi
  if test -n "$c"; then docker rm -f "$c" >/dev/null || true; fi
  if test -n "$created"; then docker network rm "$network" >/dev/null || true; fi
  rm -rf "$tmp"
}
trap cleanup EXIT
root=$PWD
(cd "$tmp"; sh "$root/tests/credentials.sh")
if test "$#" = 1; then
  cp "$binary" "$tmp/fortis-link"
  cp "$(dirname "$binary")/fortiswired" "$tmp/fortiswired"
else
  docker run --rm --network none --cap-drop ALL --user 65534:65534 -v "$PWD:/lab:ro" -w /lab "$image" \
    sh -ec 'make -s OUT=/tmp/test fortis-link fortiswired; cd /tmp/test; tar cf - fortis-link fortiswired' >"$tmp/workers.tar"
  tar xf "$tmp/workers.tar" -C "$tmp"
fi
chmod 755 "$tmp/fortis-link" "$tmp/fortiswired"
docker network create --internal "$network" >/dev/null
created=1
start() {
  dual=no
  if test "${FW_DUAL_TEST:-0}" = 1; then dual=yes; fi
  set --
  if test "${FW_MANAGED_TEST:-0}" = 1; then set -- --cap-add SETUID --cap-add SETGID; fi
  docker run -d "$@" -e FW_DUAL_STACK="$dual" --sysctl net.ipv6.conf.all.disable_ipv6=0 --sysctl net.ipv6.conf.default.disable_ipv6=0 --network "$network" --cap-drop ALL --cap-add NET_ADMIN --cap-add NET_BIND_SERVICE \
    --security-opt no-new-privileges --device /dev/net/tun:/dev/net/tun:rw \
    -e FORTIS_DISPOSABLE_LAB=yes -e FW_SHARED_GATEWAY="${FW_SHARED_GATEWAY:-no}" --tmpfs /run/fw:rw,exec,nosuid,mode=0700 \
    -v "$root/point:/point:ro" -w /run/fw "$image" sleep 1800
}
a=$(start)
b=$(start)
tar_options=
if tar --version | grep -q bsdtar; then tar_options=--no-xattrs; fi
install_role() {
  (cd "$tmp"; COPYFILE_DISABLE=1 tar $tar_options -cf - "$3" ca.pem client.pem server.pem "$2.key") |
    docker exec -i "$1" tar --no-same-owner -xf -
}
install_role "$a" client fortis-link
install_role "$b" server fortiswired
addr() { docker inspect --format '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' "$1"; }
client=$(addr "$a")
server=$(addr "$b")
test -n "$client" && test -n "$server" && test "$server" != "$client"
if test "${FW_CAPACITY_TEST:-0}" = 1; then
  . ./point/capacity.sh
  exit 0
fi
if test "${FW_DUAL_TEST:-0}" = 1; then
  docker exec "$b" cp client.pem client-1.pem
  docker exec -d "$b" sh -ec 'exec ./fortiswired --exit "$1" 41202 "$2" 2>daemon.log' sh "$server" "$client"
  docker exec -d "$b" sh -ec 'exec python3 -B /point/dual_check.py server 2>dual.log'
  docker exec "$a" python3 -B /point/dual_check.py "$client" "$server" || {
    docker exec "$b" cat daemon.log dual.log
    exit 1
  }
  exit 0
fi
if test "${FW_POOL_TEST:-0}" = 1; then
  . ./point/pool-test.sh
  exit 0
fi
start_server() {
  docker exec -d "$b" sh -ec 'echo $$ > daemon.pid; exec ./fortiswired "$1" 41202 "$2" 2>daemon.log' sh "$server" "$client"
}
start_server
docker exec -d "$b" python3 -B /point/linux_check.py dns
start_client() {
  docker exec -d "$a" python3 -B /point/agent.py client --binary ./fortis-link --credentials . \
    --local "$client" "$1" --peer "$server" 41202 --tun --control /run/fw/control
}
start_client 41201
docker exec -d "$b" python3 -B /point/linux_check.py echo
docker exec "$a" python3 -B /point/linux_check.py test || { docker exec "$b" cat daemon.log; exit 1; }
docker exec "$b" test ! -e /sys/class/net/fwpoint0
docker exec -i "$b" sh -ec 'mv client.pem approved.pem; cat > client.pem' <"$tmp/alternate.pem"
docker exec "$a" python3 -B /point/linux_check.py reject "$client" "$server"
docker exec "$b" grep -q "peer pin" daemon.log
docker exec "$b" mv approved.pem client.pem
sleep .5
docker exec "$b" test ! -e /sys/class/net/fwpoint0
docker exec "$a" python3 -B /point/linux_check.py new-port "$client" "$server"
docker exec "$b" sh -ec 'test "$(grep -c "Private point active" daemon.log)" = 3'
echo "Native server rejected a mismatched pin and reconnected on a new source port"
sleep .5
if test "${FW_FLUTTER_TEST:-0}" = run; then
  python3 -B point/relay.py "$a" "$PWD/../../vpn" run
  exit 0
fi
if test "${FW_FLUTTER_TEST:-0}" = 1; then
  python3 -B point/relay.py "$a" "$PWD/../../vpn"
  sleep 1
fi
docker exec -d "$a" python3 -B /point/linux_check.py loss
for i in $(seq 1 60); do
  if docker exec "$a" test -f active; then break; fi
  sleep .25
done
docker exec "$a" test -f active
docker kill "$b" >/dev/null
for i in $(seq 1 45); do
  if docker exec "$a" test -f closed; then break; fi
  sleep .25
done
docker exec "$a" test -f closed
echo "Peer loss closed the control channel and removed the TUN interface"
