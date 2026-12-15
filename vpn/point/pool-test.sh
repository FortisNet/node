# Sourced by linux-test.sh with two existing containers and a private network.
set -eu
test -n "$a" && test -n "$b" && test -n "$tmp"
c=$(start)
second=$(addr "$c")
# Use a second leaf signed by the same CA with the same SAN.
docker exec "$b" sh -ec 'cp client.pem client-1.pem; cp client.pem client-2.pem'
docker exec "$b" sh -ec '
  if timeout 2 ./fortiswired --pool "$1" 41202 "$2" "$3" 2>duplicate.log; then exit 1; fi
  grep -q "duplicate client certificate" duplicate.log
' sh "$server" "$client" "$second"
docker exec -i "$b" sh -ec 'cat > client-2.pem' <"$tmp/alternate.pem"
install_role "$c" client fortis-link
if test "${FW_MANAGED_TEST:-0}" = 1; then
  . ./point/managed-test.sh
fi
start_pool() {
  if test "${FW_MANAGED_TEST:-0}" = 1; then
    docker exec -d "$b" sh -ec 'echo $$ > daemon.pid; unset FORTIS_DISPOSABLE_LAB; exec ./fortiswired --gateway 2>daemon.log'
    return
  fi
  docker exec -d "$b" sh -ec 'echo $$ > daemon.pid; exec ./fortiswired --pool "$1" 41202 "$2" "$3" 2>daemon.log' sh "$server" "$client" "$second"
}
start_pool
docker exec -d "$b" python3 -B /point/pool_check.py dns 0 192.0.2.1
docker exec -d "$b" python3 -B /point/pool_check.py dns 1 192.0.2.3
agent() {
  docker exec -d "$1" sh -ec 'exec python3 -B /point/agent.py client --pool --binary ./fortis-link --credentials . --local "$1" 41301 --peer "$2" "$3" --tun --control /run/fw/control 2>agent.log' sh "$2" "$server" "$3"
}
await_file() {
  for attempt in $(seq 1 70); do
    if docker exec "$1" test -e "$2"; then return; fi
    sleep .1
  done
  docker exec "$b" cat daemon.log
  docker exec "$1" sh -c 'cat agent.log exercise.log'
  exit 1
}
exercise() {
  docker exec "$1" rm -f finish live closed
  docker exec -d "$1" sh -ec 'exec python3 -B /point/pool_check.py exercise "$1" 2>exercise.log' sh "$2"
  await_file "$1" live
}
probe() {
  docker exec "$1" sh -ec 'rm -f ok; touch probe'
  await_file "$1" ok
}
finish() {
  docker exec "$1" touch finish
  await_file "$1" closed
}
agent "$a" "$client" 41202
agent "$c" "$second" 41203
exercise "$a" 192.0.2.1
if test "${FW_PAID_TEST:-0}" = 1; then
  probe "$a"
  issue_snapshot 2 revoke
  for attempt in $(seq 1 40); do
    if docker exec "$b" test ! -e /sys/class/net/fwpoint0; then
      echo "Signed paid lease passed DNS, replay rejection and active revocation"
      exit 0
    fi
    sleep .1
  done
  exit 1
fi
if test "${FW_MANAGED_TEST:-0}" = 1; then
  # Simulate a torn grant on the idle sibling. It must be quarantined and
  # recover without restarting the worker or interrupting the first device.
  docker exec "$b" sh -ec '
    cd /var/lib/fortis/fortiswire
    cp slot-2 saved
    printf invalid > slot-2
    for attempt in $(seq 1 40); do
      if grep -q "Gateway slot disabled: registry error" /run/fw/daemon.log; then exit 0; fi
      sleep .1
    done
    exit 1'
  probe "$a"
  docker exec "$b" sh -ec 'cd /var/lib/fortis/fortiswire && mv saved slot-2'
  sleep .5
fi
# The first client's identity must fail on the second slot.
await_file "$c" control
docker exec "$c" python3 -B /point/pool_check.py reject
docker exec "$b" grep -q "peer pin" daemon.log
probe "$a"
for suffix in pem key; do
  docker exec -i "$c" sh -ec 'umask 077; cat > "client.$1"' sh "$suffix" <"$tmp/alternate.$suffix"
done
sleep .5
if test "${FW_SHARED_GATEWAY:-no}" = yes && test "${FW_CHURN_TEST:-0}" = 1; then
  initial=$(docker exec "$b" python3 -B /point/pool_churn.py descriptors)
  docker exec "$c" python3 -B /point/pool_churn.py cycle || {
    docker exec "$c" cat agent.log
    docker exec "$b" cat daemon.log
    exit 1
  }
  probe "$a"
  final=$(docker exec "$b" python3 -B /point/pool_churn.py descriptors)
  echo "Shared daemon descriptors by PID before $initial after $final"
  test "$initial" = "$final"
  finish "$a"
  exit 0
fi
if test "${FW_SHARED_GATEWAY:-no}" = yes && test "${FW_STALL_TEST:-0}" = 1; then
  # Stop only the privileged descriptor broker. The child must keep serving
  # the first device and discard a late reply before reusing slot two.
  docker exec "$b" sh -ec 'kill -STOP "$(cat daemon.pid)"'
  docker exec -d "$c" sh -ec 'python3 -B /point/pool_check.py reject && touch expired'
  docker exec "$b" sh -ec '
    for i in $(seq 1 60); do
      if grep -q "^Adapter request expired" daemon.log; then exit 0; fi
      sleep .1
    done
    cat daemon.log
    exit 1'
  probe "$a"
  docker exec "$b" sh -ec 'kill -CONT "$(cat daemon.pid)"'
  await_file "$c" expired
  docker exec "$b" sh -ec '
    for i in $(seq 1 40); do
      if grep -q "^Late adapter reply discarded" daemon.log; then exit 0; fi
      sleep .05
    done
    cat daemon.log
    exit 1'
  docker exec "$b" test ! -e /sys/class/net/fwpoint1
  probe "$a"
  echo "Stalled broker isolated, late TUN released, first device stayed live"
fi
exercise "$c" 192.0.2.3
probe "$a"
probe "$c"
if test "${FW_ROAM_TEST:-0}" != 0; then
  test "${FW_MANAGED_TEST:-0}" = 1
  check_roaming
  exit 0
fi
if test "${FW_SAMPLE_POOL:-0}" = 1; then
  docker exec "$b" python3 -B /point/pool_sample.py
  probe "$a"
  probe "$c"
  finish "$a"
  finish "$c"
  exit 0
fi
finish "$a"
probe "$c"
docker exec "$b" test ! -e /sys/class/net/fwpoint0
docker exec "$b" test -e /sys/class/net/fwpoint1
exercise "$a" 192.0.2.1
probe "$c"
finish "$c"
probe "$a"
finish "$a"
if test "${FW_SHARED_GATEWAY:-no}" = yes; then
  exercise "$c" 192.0.2.3
  docker exec -d "$b" python3 -B /point/linux_check.py echo
  docker exec "$a" sh -ec 'mkdir wrong; cp ca.pem server.pem wrong/'
  for suffix in pem key; do
    docker exec -i "$a" sh -ec 'umask 077; cat > "wrong/client.$1"' sh "$suffix" <"$tmp/alternate.$suffix"
  done
  docker exec "$a" python3 -B /point/handover_check.py "$client" "$server" || {
    docker exec "$b" cat daemon.log
    exit 1
  }
  probe "$c"
  finish "$c"
fi
if test "${FW_FLUTTER_TEST:-0}" = 1; then
  python3 -B point/relay.py "$a" "$PWD/../../vpn"
fi
# Revoke an active slot, refuse its next handshake and leave its sibling live.
docker exec "$a" rm -f active closed
docker exec -d "$a" python3 -B /point/linux_check.py loss
await_file "$a" active
exercise "$c" 192.0.2.3
if test "${FW_MANAGED_TEST:-0}" = 1; then
  change_pin revoke 1 client
else
  docker exec "$b" touch revoked-1
fi
await_file "$a" closed
docker exec "$b" test ! -e /sys/class/net/fwpoint0
docker exec "$a" python3 -B /point/pool_check.py reject
probe "$c"
if test "${FW_MANAGED_TEST:-0}" = 1; then
  check_managed
  exit 0
fi
docker exec "$b" rm revoked-1
finish "$c"
open_pair() {
  for id in "$a" "$c"; do
    docker exec "$id" sh -ec 'rm -f active closed'
    docker exec -d "$id" python3 -B /point/linux_check.py loss
    await_file "$id" active
  done
}
await_release() {
  await_file "$a" closed
  await_file "$c" closed
  docker exec "$b" test ! -e /sys/class/net/fwpoint0
  docker exec "$b" test ! -e /sys/class/net/fwpoint1
}
if test "${FW_SHARED_GATEWAY:-no}" = yes; then
  for role in worker broker; do
    open_pair
    docker exec "$b" python3 -B /point/pool_failure.py "$role"
    await_release
    # Restart on the original addresses and ports. Existing clients must
    # authenticate again and suspension must survive the process boundary.
    docker exec "$b" touch revoked-1
    start_pool
    exercise "$c" 192.0.2.3
    docker exec "$a" python3 -B /point/pool_check.py reject
    docker exec "$b" test ! -e /sys/class/net/fwpoint0
    probe "$c"
    docker exec "$b" rm revoked-1
    exercise "$a" 192.0.2.1
    probe "$a"
    probe "$c"
    finish "$a"
    finish "$c"
    echo "Shared $role crash released both clients. Restart enforced suspension and fresh DNS."
  done
fi
open_pair
docker exec "$b" sh -ec 'kill -TERM "$(cat daemon.pid)"'
await_release
echo "Two isolated clients passed certificate rejection, concurrent DNS, independent reconnect and cleanup"
