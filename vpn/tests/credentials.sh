#!/bin/sh
# Use only inside a fresh private temporary directory.
set -eu
umask 077
openssl req -new -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 1 \
  -addext 'keyUsage=critical,keyCertSign,cRLSign' -subj /CN=Disposable-Lab-CA -addext 'basicConstraints=critical,CA:TRUE' \
  -keyout ca.key -out ca.pem
for role in client server outsider alternate; do
  name=$role
  if test "$role" = alternate; then name=client; fi
  openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
    -subj "/CN=$name.test" -keyout "$role.key" -out "$role.csr"
  printf 'basicConstraints=critical,CA:FALSE\nsubjectAltName=DNS:%s.test\nkeyUsage=critical,digitalSignature\n' "$name" > ext
  if test "$role" = server; then
    printf '%s\n' 'extendedKeyUsage=serverAuth' >> ext
  fi
  openssl x509 -req -days 1 -in "$role.csr" -CA ca.pem -CAkey ca.key -CAcreateserial \
    -out "$role.pem" -extfile ext
done
