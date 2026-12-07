#!/usr/bin/env sh
set -eu

project_dir=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
version=3.5.10
name=openssl-$version.tar.gz
archive="$project_dir/.deps/$name"
checksum=809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03

verify() {
  actual=$(openssl dgst -sha256 -r "$1" | cut -d ' ' -f 1)
  if [ "$actual" != "$checksum" ]; then
    echo "OpenSSL archive checksum mismatch: $actual" >&2
    exit 1
  fi
}

mkdir -p "$project_dir/.deps"
if [ -f "$archive" ]; then
  verify "$archive"
else
  temporary=$(mktemp "$archive.XXXXXX")
  trap 'rm -f "$temporary"' EXIT HUP INT TERM
  curl -fsSL "https://github.com/openssl/openssl/releases/download/openssl-$version/$name" -o "$temporary"
  verify "$temporary"
  mv "$temporary" "$archive"
fi
