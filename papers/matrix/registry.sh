#!/bin/sh
# Host generates disposable certificates. Only public data enters the container.
set -eu
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
git archive 3c6df6e3ea6bc28f76af4a1ec0c22fe0cfa335fa vpn > "$d/src.tar"
cd "$d"
tar xf src.tar
mkdir public
sh vpn/tests/credentials.sh >&2
cp ca.pem public/
printf '%s\n' 'basicConstraints=critical,CA:FALSE' 'subjectAltName=DNS:client.test' 'keyUsage=critical,digitalSignature' >client.ext
for i in $(seq 1 32); do
  openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
    -subj /CN=client.test -keyout client.key -out request.csr 2>/dev/null
  openssl x509 -req -days 1 -in request.csr -CA ca.pem -CAkey ca.key -CAcreateserial \
    -out device.pem -extfile client.ext 2>/dev/null
  id=$(openssl x509 -in device.pem -outform DER | openssl dgst -sha256 | awk '{print $NF}')
  { echo "grant $i $id"; cat device.pem; } > "public/request$i"
done
cat >public/timer.cpp <<'CPP'
#include <chrono>
#include <cstdio>
#include <cstdlib>
int main(){
  using Clock=std::chrono::steady_clock;
  auto start=Clock::now();
  if(std::system("sh /public/grant.sh")) return 1;
  std::printf("%lld\n",(long long)std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count());
}
CPP
cat >public/grant.sh <<'SCRIPT'
set -eu
for i in $(seq 1 "$N"); do
  /tmp/gateway --manage < "/public/request$i" >/dev/null
done
SCRIPT
docker run --rm --network none --cap-drop ALL --security-opt no-new-privileges \
  -v "$PWD/vpn:/lab:ro" -v "$PWD/public:/public:ro" fortiswire-compare:local sh -ec '
  g++ -O3 -std=c++20 -I/lab/include /lab/src/fortiswired.cpp -lssl -lcrypto -o /tmp/gateway
  g++ -O2 /public/timer.cpp -o /tmp/timer
  mkdir -p /var/lib/fortis
  cd /var/lib/fortis
  echo trial,registered,grant_us
  for trial in 1 2 3; do
    for n in 1 8 16 32; do
      mkdir -m 711 fortiswire
      cp /public/ca.pem fortiswire/
      echo private 198.51.100.2 $(yes roam | head -n "$n") >fortiswire/gateway.conf
      us=$(N=$n /tmp/timer)
      test "$(ls fortiswire/slot-* | wc -l)" -eq "$n"
      test "$(ls fortiswire/pin-* | wc -l)" -eq "$n"
      echo "$trial,$n,$us"
      mv fortiswire "done-$trial-$n"
    done
  done'
