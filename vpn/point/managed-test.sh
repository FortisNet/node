# Sourced by pool-test.sh in an isolated Docker network.
test "${FW_SHARED_GATEWAY:-no}" = yes
docker exec "$b" sh -ec '
  state=/var/lib/fortis/fortiswire
  mkdir -p "$state"
  chmod 711 "$state"
  cp ca.pem server.key server.pem "$state/"
  chmod 600 "$state/server.key"
  printf "private %s %s %s\n" "$1" "$2" "$3" > "$state/gateway.conf"
' sh "$server" "$client" "$second"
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
