#!/usr/bin/env python3
"""Build the two unsigned channel indexes from verified release manifests."""
import argparse
import hashlib
from pathlib import Path
import re
import time

ARCHITECTURES = ('x86_64', 'aarch64')
VERSION = re.compile(r'[A-Za-z0-9._-]{1,64}')
DIGEST = re.compile(r'[a-f0-9]{64}')


def release_entry(folder, architecture, version):
    asset = folder / f'fortis-node-{architecture}'
    manifest = asset.with_suffix('.manifest').read_bytes()
    fields = dict(line.split('=', 1) for line in manifest.decode().splitlines())
    size, interface = int(fields['bytes']), int(fields.get('host_interface', '1'))
    binary = asset.read_bytes()
    if (fields['version'] != version or fields['architecture'] != architecture
            or fields['runtime'] != 'linux-musl-static-v1' or not 1 <= interface <= 1000
            or size < 64 or size != len(binary) or hashlib.sha256(binary).hexdigest() != fields['sha256']):
        raise ValueError(f'{architecture} manifest does not match the release')
    return ['release', version, hashlib.sha256(manifest).hexdigest(), str(size), str(interface)]


def prepare(previous, entry, channel, stamp):
    sequence, entries = 0, []
    if previous.is_file():
        lines = previous.read_text().splitlines()
        if (len(lines) < 5 or lines[0] != 'format=2' or not lines[1].startswith('sequence=')
                or not lines[2].startswith('published_ms=') or not lines[3].startswith('expires_ms=')
                or lines[4] != f'channel={channel}'):
            raise ValueError('previous index format or channel does not match')
        sequence = int(lines[1].split('=', 1)[1])
        if sequence < 1:
            raise ValueError('previous sequence is invalid')
        for line in lines[5:]:
            kind, version, digest, size, interface = line.split('\t')
            if (kind != 'release' or not VERSION.fullmatch(version) or version in ('.', '..')
                    or not DIGEST.fullmatch(digest) or int(size) < 64 or not 1 <= int(interface) <= 1000
                    or any(item[1] == version for item in entries)):
                raise ValueError('invalid or duplicate previous release entry')
            entries.append([kind, version, digest, size, interface])
    match = next((item for item in entries if item[1] == entry[1]), None)
    if match is None:
        entries.append(entry)
    elif match != entry:
        raise ValueError('a published version cannot be replaced with different content')
    if len(entries) > 1000:
        raise ValueError('channel index exceeds the host entry limit')
    return (f'format=2\nsequence={sequence + 1}\npublished_ms={stamp}\n'
            f'expires_ms={stamp + 30 * 86400 * 1000}\nchannel={channel}\n'
            + ''.join('\t'.join(item) + '\n' for item in entries))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('version')
    parser.add_argument('channel', choices=('stable', 'edge'))
    parser.add_argument('release', type=Path)
    parser.add_argument('previous', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    if not VERSION.fullmatch(args.version) or args.version in ('.', '..') or args.version.startswith('commit-'):
        parser.error('choose a versioned release, such as 0.0.1')
    stamp = int(time.time() * 1000)
    args.output.mkdir()
    for architecture in ARCHITECTURES:
        name = f'index-{architecture}'
        entry = release_entry(args.release, architecture, args.version)
        (args.output / name).write_text(prepare(args.previous / name, entry, args.channel, stamp))


if __name__ == '__main__':
    main()
