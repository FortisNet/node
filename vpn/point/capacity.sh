# Sourced from linux-test.sh. Both namespaces are on the internal bridge.
test "${FW_SHARED_GATEWAY:-no}" = yes
(
  cd "$tmp"
  umask 077
  mkdir pins peers
  printf '%s\n' 'basicConstraints=critical,CA:FALSE' 'subjectAltName=DNS:client.test' \
    'keyUsage=critical,digitalSignature' >client.ext
  for slot in $(seq 1 32); do
    mkdir "peers/$slot"
    openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
      -subj /CN=client.test -keyout "peers/$slot/client.key" -out request.csr
    openssl x509 -req -days 1 -in request.csr -CA ca.pem -CAkey ca.key -CAcreateserial \
      -out "pins/client-$slot.pem" -extfile client.ext
    cp "pins/client-$slot.pem" "peers/$slot/client.pem"
    cp ca.pem server.pem "peers/$slot/"
  done
)
for group in peers pins; do
  id=$a
  if test "$group" = pins; then id=$b; fi
  (cd "$tmp/$group"; COPYFILE_DISABLE=1 tar $tar_options -cf - .) |
    docker exec -i "$id" tar --no-same-owner -xf -
done
docker exec -d "$b" sh -ec '
  echo $$ >daemon.pid
  addr=$1
  client=$2
  set --
  for i in $(seq 1 32); do set -- "$@" "$client"; done
  exec ./fortiswired --pool "$addr" 41202 "$@" 2>daemon.log
' sh "$server" "$client"
docker exec -d "$b" sh -ec 'exec python3 -B /point/capacity.py dns 2>dns.log'
docker exec "$b" sh -ec '
  for i in $(seq 1 100); do
    if test -e dns-ready; then exit 0; fi
    sleep .05
  done
  cat dns.log
  exit 1'
docker exec "$a" python3 -B /point/capacity.py "$client" "$server" || {
  docker exec "$b" cat daemon.log dns.log
  exit 1
}
docker exec "$b" sh -ec '
  test "$(grep -c "^Private point active" daemon.log)" = 32
  for i in $(seq 1 80); do
    if ! ls /sys/class/net/fwpoint* >/dev/null 2>&1; then exit 0; fi
    sleep .1
  done
  exit 1'
echo "All 32 server adapters removed"
