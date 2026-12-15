# Sourced by pool-test.sh in an isolated Docker network.
test "${FW_SHARED_GATEWAY:-no}" = yes
first_sources=$client
if test "${FW_ROAM_TEST:-0}" != 0; then
  alternate_path=$(start)
  unknown_path=$(start)
  install_role "$alternate_path" client fortis-link
  install_role "$unknown_path" client fortis-link
  first_sources=$client,$(addr "$alternate_path")
  if test "$FW_ROAM_TEST" = dynamic; then
    first_sources=roam
    # Same CA and SAN, different device pin.
    for suffix in pem key; do
      docker exec -i "$unknown_path" sh -ec 'umask 077; cat > "client.$1"' sh "$suffix" <"$tmp/alternate.$suffix"
    done
  fi
fi
docker exec "$b" sh -ec '
  state=/var/lib/fortis/fortiswire
  mkdir -p "$state"
  chmod 711 "$state"
  cp ca.pem server.key server.pem "$state/"
  chmod 600 "$state/server.key"
  if test "$4" = 1; then
    for bad in "$3," "$3,$3" "$3,$1" "$3,*" "$3,10.1.1.1,10.1.1.2,10.1.1.3,10.1.1.4"; do
      printf "private %s %s\n" "$1" "$bad" > "$state/gateway.conf"
      if ./fortiswired --manage </dev/null 2>invalid.log; then exit 1; fi
      grep -Eq "literal IPv4 required|distinct endpoints|too many gateway sources" invalid.log
    done
  fi
  printf "private %s %s %s\n" "$1" "$2" "$3" > "$state/gateway.conf"
' sh "$server" "$first_sources" "$second" "${FW_ROAM_TEST:-0}"
change_pin() {
  id_hash=$(openssl x509 -in "$tmp/$3.pem" -outform DER | openssl dgst -sha256 -r | cut -d' ' -f1)
  {
    printf '%s %s %s\n' "$1" "$2" "$id_hash"
    if test "$1" = grant; then cat "$tmp/$3.pem"; fi
  } | docker exec -i "$b" ./fortiswired --manage
}
refuse_pin() {
  if change_pin "$@"; then echo 'Unexpected registry acceptance' >&2; exit 1; fi
}
change_pin grant 1 client
change_pin grant 1 client
refuse_pin grant 2 client
refuse_pin grant 2 server
refuse_pin revoke 2 client
change_pin grant 2 alternate

if test "${FW_PAID_TEST:-0}" = 1; then
  docker exec "$b" sh -ec 'cd /var/lib/fortis/fortiswire && sed -i s/^private/paid-private/ gateway.conf'
  openssl genpkey -algorithm ED25519 -out "$tmp/leases.key"
  openssl pkey -in "$tmp/leases.key" -pubout -outform DER | tail -c 32 | od -An -tx1 | tr -d ' \n' |
    docker exec -i "$b" sh -ec 'cat >/var/lib/fortis/fortiswire/lease.pub'
  issue_snapshot() {
    now=$(date +%s)
    {
      echo "FortisWire-v1 $server $1 $now"
      if test "$2" = allow; then
        printf '1 %s %s\n' "$(openssl x509 -in "$tmp/client.pem" -outform DER | openssl dgst -sha256 -r | cut -d' ' -f1)" "$((now+300))"
      fi
    } >"$tmp/snapshot"
    {
      openssl pkeyutl -sign -rawin -inkey "$tmp/leases.key" -in "$tmp/snapshot" | od -An -tx1 | tr -d ' \n'
      echo
      cat "$tmp/snapshot"
    } >"$tmp/signed"
    docker exec -i "$b" ./fortiswired --leases <"$tmp/signed"
  }
  issue_snapshot 1 allow
  if docker exec -i "$b" ./fortiswired --leases <"$tmp/signed"; then exit 1; fi
  if sed 's/FortisWire-v1/FortisWire-v2/' "$tmp/signed" | docker exec -i "$b" ./fortiswired --leases; then exit 1; fi
fi

check_managed() {
  docker exec "$b" sh -ec '
    worker=$(cat /proc/$(cat daemon.pid)/task/$(cat daemon.pid)/children)
    grep -Eq "^Uid:[[:space:]]+65533" /proc/${worker% }/status
    grep -Eq "^CapEff:[[:space:]]+0+$" /proc/${worker% }/status'
  refuse_pin grant 1 client
  change_pin revoke 1 client
  probe "$c"
  finish "$c"
  docker exec "$b" python3 -B /point/pool_failure.py broker-restart
  start_pool
  exercise "$c" 192.0.2.3
  docker exec "$a" python3 -B /point/pool_check.py reject
  probe "$c"
  # Rotate to a different certificate for the same authenticated name.
  openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -subj /CN=client.test \
    -keyout "$tmp/new.key" -out "$tmp/new.csr"
  openssl x509 -req -days 1 -in "$tmp/new.csr" -CA "$tmp/ca.pem" -CAkey "$tmp/ca.key" \
    -CAcreateserial -extfile "$tmp/ext" -out "$tmp/new.pem"
  change_pin grant 1 new
  change_pin revoke 1 client
  refuse_pin grant 1 client
  for suffix in pem key; do
    docker exec -i "$a" sh -ec 'cat > "client.$1"' sh "$suffix" <"$tmp/new.$suffix"
  done
  exercise "$a" 192.0.2.1
  probe "$c"
  finish "$a"
  finish "$c"
  echo "Managed gateway enforced revocation across restart and protected the replacement."
}

check_roaming() {
  agent "$alternate_path" "$(addr "$alternate_path")" 41202
  agent "$unknown_path" "$(addr "$unknown_path")" 41202
  await_file "$unknown_path" control
  # Neither a disallowed path nor an allowed path with the wrong pin can displace the incumbent.
  docker exec "$unknown_path" python3 -B /point/pool_check.py reject
  probe "$a"
  finish "$a"
  exercise "$alternate_path" 192.0.2.1
  probe "$c"
  finish "$alternate_path"
  # Use the loss observer for forced teardown. The continuous DNS probe
  # treats interruption as a failure by design.
  docker exec "$alternate_path" rm -f active closed
  docker exec -d "$alternate_path" python3 -B /point/linux_check.py loss
  await_file "$alternate_path" active
  change_pin revoke 1 client
  await_file "$alternate_path" closed
  docker exec "$alternate_path" python3 -B /point/pool_check.py reject
  docker exec "$a" python3 -B /point/pool_check.py reject
  docker exec "$b" test ! -e /sys/class/net/fwpoint0
  probe "$c"
  finish "$c"
  echo "Source change ($FW_ROAM_TEST) preserved the inner address, rejected an unauthorized client and enforced revocation."
}
