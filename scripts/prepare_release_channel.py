#!/usr/bin/env python3
"""Build versioned channel indexes and their legacy projections from signed releases."""
import argparse
import hashlib
from pathlib import Path
import re
import time

from native_release import node_os_bounds

ARCHITECTURES = ('x86_64', 'aarch64')
VERSION = re.compile(r'[A-Za-z0-9._-]{1,64}')
DIGEST = re.compile(r'[a-f0-9]{64}')
INDEX_LIMIT = 256 * 1024


def release_entry(folder, architecture, version):
    asset = folder / f'fortis-node-{architecture}'
    manifest = asset.with_suffix('.manifest').read_bytes()
    lines = manifest.decode().splitlines()
    fields = dict(line.split('=', 1) for line in lines)
    minimum, maximum = node_os_bounds(fields.get('min_node_os_version'), fields.get('max_node_os_version'))
    expected_fields = {'1': 7, '2': 9, '3': 10}.get(fields['format'], 0)
    expected_fields += ('host_interface' in fields) + (maximum is not None)
    size, interface = int(fields['bytes']), int(fields.get('host_interface', '1'))
    binary = asset.read_bytes()
    if (len(manifest) > 1024 or len(fields) != len(lines) or len(fields) != expected_fields
            or (fields['format'] == '3') != (minimum is not None)
            or fields['version'] != version or fields['architecture'] != architecture
            or fields['runtime'] != 'linux-musl-static-v1' or fields['storage_epoch'] != '1'
            or not 1 <= interface <= 1000 or not 64 <= size <= 134217728
            or size != len(binary) or hashlib.sha256(binary).hexdigest() != fields['sha256']):
        raise ValueError(f'{architecture} manifest does not match the release')
    return ['release', version, hashlib.sha256(manifest).hexdigest(), str(size), str(interface),
            minimum or '-', maximum or '-']


def release_entries(folder, version):
    entries = {arch: release_entry(folder, arch, version) for arch in ARCHITECTURES}
    if len({tuple(entry[4:]) for entry in entries.values()}) != 1:
        raise ValueError('release architectures disagree on host compatibility')
    return entries


def read_previous(path, index_format, channel):
    if not path.is_file():
        return 0, []
    text = path.read_text()
    lines = text.splitlines()
    if (len(text.encode()) > INDEX_LIMIT or len(lines) < 5 or len(lines) > 1005
            or not text.endswith('\n') or lines[0] != f'format={index_format}'
            or not lines[1].startswith('sequence=') or not lines[2].startswith('published_ms=')
            or not lines[3].startswith('expires_ms=') or lines[4] != f'channel={channel}'):
        raise ValueError('previous index format or channel does not match')
    sequence = int(lines[1].split('=', 1)[1])
    if sequence < 1:
        raise ValueError('previous sequence is invalid')
    entries, seen = [], set()
    for line in lines[5:]:
        entry = line.split('\t')
        if len(entry) != (5 if index_format == 2 else 7):
            raise ValueError('invalid previous release entry')
        if index_format == 2:
            entry += ['-', '-']
        kind, version, digest, size, interface, minimum, maximum = entry
        node_os_bounds(None if minimum == '-' else minimum, None if maximum == '-' else maximum)
        if (kind != 'release' or not VERSION.fullmatch(version) or version in ('.', '..')
                or not DIGEST.fullmatch(digest) or not 64 <= int(size) <= 134217728
                or not 1 <= int(interface) <= 1000 or version in seen):
            raise ValueError('invalid or duplicate previous release entry')
        entries.append(entry)
        seen.add(version)
    return sequence, entries


def render(entries, index_format, sequence, channel, stamp):
    columns = 7 if index_format == 3 else 5
    text = (f'format={index_format}\nsequence={sequence}\npublished_ms={stamp}\n'
            f'expires_ms={stamp + 30 * 86400 * 1000}\nchannel={channel}\n'
            + ''.join('\t'.join(item[:columns]) + '\n' for item in entries))
    if len(entries) > 1000 or len(text.encode()) > INDEX_LIMIT:
        raise ValueError('channel index exceeds the host limits')
    return text


def prepare(previous_legacy, previous_versioned, entry, channel, stamp):
    legacy_sequence, legacy = read_previous(previous_legacy, 2, channel)
    versioned_sequence, versioned = read_previous(previous_versioned, 3, channel)
    if versioned_sequence:
        projection = [item for item in versioned if item[5] == '-']
        if legacy != projection[:len(legacy)]:
            raise ValueError('legacy and versioned indexes disagree on release history')
    else:
        versioned = legacy
    match = next((item for item in versioned if item[1] == entry[1]), None)
    if match is None:
        versioned.append(entry)
    elif match != entry:
        raise ValueError('a published version cannot be replaced with different content')
    legacy = [item for item in versioned if item[5] == '-']
    sequence = max(legacy_sequence, versioned_sequence)
    # The first v3 revision is newer than its legacy sibling even when a
    # host retrieves that sibling before the v3 assets are available.
    return (render(legacy, 2, sequence + 1, channel, stamp),
            render(versioned, 3, sequence + 2, channel, stamp))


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
    entries = release_entries(args.release, args.version)
    indexes = {}
    for arch, entry in entries.items():
        legacy, versioned = f'index-{arch}', f'index-v3-{arch}'
        indexes[legacy], indexes[versioned] = prepare(args.previous / legacy, args.previous / versioned,
                                                     entry, args.channel, stamp)
    args.output.mkdir()
    for name, value in indexes.items():
        (args.output / name).write_text(value)


if __name__ == '__main__':
    main()
