#!/usr/bin/env python3
"""Measure native production coverage from unit tests and integration replays."""

import argparse
import concurrent.futures
import fcntl
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile

import verify

OUTPUT = verify.PROJECT / 'build-lint-coverage'
PRODUCTION = 'build/fortis_node'
INSTRUMENT = '-fprofile-instr-generate -fcoverage-mapping'


def toolchain():
    names = ('clang', 'clang++', 'llvm-profdata', 'llvm-cov')
    if sys.platform == 'darwin':
        # Use the system compiler shims so Clang gets Xcode's selected SDK.
        return ('/usr/bin/clang', '/usr/bin/clang++',
                *(verify.run(['xcrun', '--find', name]).strip() for name in names[2:]))
    for suffix in ('-18', ''):
        tools = tuple(shutil.which(name + suffix) for name in names)
        if all(tools):
            return tools
    raise RuntimeError('install matching clang, clang++, llvm-profdata and llvm-cov tools')


def run_suite(tree, commands, profiles, jobs, *, kind):
    logs = OUTPUT / 'logs'
    if kind == 'integration':
        logs /= kind
    logs.mkdir(parents=True, exist_ok=True)
    for previous in logs.glob('[0-9][0-9][0-9]-*.log'):
        previous.unlink()
    timeout = verify.UNIT_TIMEOUT_SECONDS if kind == 'unit' else 180

    def run_test(item):
        index, command = item
        name = Path(command[0] if kind == 'unit' else command[1]).stem
        log_path = logs / f'{index:03d}-{name}.log'
        with log_path.open('w') as log:
            env = {**os.environ, 'LLVM_PROFILE_FILE': str(profiles / f'{index}-%m-%p.profraw')}
            process = subprocess.Popen(command, cwd=tree, env=env, stdout=log,
                                       stderr=subprocess.STDOUT, start_new_session=True)
            try:
                code = process.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                process.wait()
                code = 124
        return command, code, log_path

    failures = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for command, code, log in pool.map(run_test, enumerate(commands, 1)):
            if code:
                failures += 1
                print(f'FAIL ({code}) {shlex.join(command)}; see {log}', file=sys.stderr, flush=True)
    print(f'{len(commands) - failures}/{len(commands)} {kind} test commands passed', flush=True)
    return not failures


def collect_profiles(commands, directory, *, kind):
    profiles = sorted(directory.glob('*.profraw'))
    profiled = {int(path.name.split('-', 1)[0]) for path in profiles}
    missing = [
        shlex.join(command) for index, command in enumerate(commands, 1)
        if (kind == 'unit' or any(arg.startswith('build/') for arg in command[1:]))
        and index not in profiled
    ]
    if missing:
        raise RuntimeError('missing coverage profiles for: ' + ', '.join(missing))
    if not profiles:
        raise RuntimeError(f'no {kind} coverage profiles')
    return profiles


def merge_profiles(profdata, inputs, output, *, remove_main=False):
    listing = output.with_suffix('.inputs')
    listing.write_text(''.join(f'{path}\n' for path in inputs))
    merge = [profdata, 'merge', f'--input-files={listing}']
    if remove_main:
        records = subprocess.check_output(merge + ['--text', '-o', '-'], text=True)
        filtered = output.with_suffix('.txt')
        filtered.write_text('\n\n'.join(
            record for record in records.split('\n\n') if not record.startswith('main\n')))
        merge = [profdata, 'merge', filtered]
    subprocess.run(merge + ['-o', output], check=True)


def production_profile_signature(tree, temporary):
    # Identify production samples through LLVM's %m module signature. The
    # help probe identifies the signature and contributes no coverage hits.
    directory = temporary / 'production-signature'
    directory.mkdir()
    env = {**os.environ, 'LLVM_PROFILE_FILE': str(directory / '%m.profraw')}
    subprocess.run([PRODUCTION, '--help'], cwd=tree, env=env,
                   stdout=subprocess.DEVNULL, check=True, timeout=30)
    profiles = list(directory.glob('*.profraw'))
    if len(profiles) != 1:
        raise RuntimeError('could not identify the production profile signature')
    return profiles[0].stem


def merge_integration(profdata, profiles, directory, signature):
    production, fixtures = [], []
    for path in profiles:
        module = path.stem.split('-', 2)[1]
        (production if module == signature else fixtures).append(path)
    if not production:
        raise RuntimeError('no integration profiles from the production executable')
    if fixtures:
        filtered = directory / 'fixtures.profdata'
        merge_profiles(profdata, fixtures, filtered, remove_main=True)
        production.append(filtered)
    output = directory / 'integration.profdata'
    merge_profiles(profdata, production, output)
    return output


def apply_hits(mapped, measured):
    for name, metric in mapped.items():
        covered = measured.get(name, {}).get('covered', 0)
        count = metric['count']
        if covered > count:
            raise RuntimeError(f'{name}: test hits exceed the production coverage map')
        metric['covered'] = covered
        metric['percent'] = 100 * covered / count if count else 0
        if 'notcovered' in metric:
            metric['notcovered'] = count - covered


def write_reports(tree, cov, profile, directory):
    inputs = [cov, 'export', '-summary-only', PRODUCTION, '--sources', 'src']
    baseline = json.loads(subprocess.check_output(
        inputs + ['--empty-profile'], cwd=tree, text=True))
    actual = json.loads(subprocess.check_output(
        inputs + [f'-instr-profile={profile}'], cwd=tree, text=True))
    mapped, measured = baseline['data'][0], actual['data'][0]
    files = {item['filename']: item['summary'] for item in measured['files']}
    # LLVM omits some mappings when the test profile contains fixture variants
    # with incompatible hashes. Preserve the production denominator and use
    # only hits LLVM can attribute to the exact production mappings.
    for item in mapped['files']:
        apply_hits(item['summary'], files.get(item['filename'], {}))
        item['filename'] = str((tree / item['filename']).resolve().relative_to(verify.PROJECT))
    apply_hits(mapped['totals'], measured['totals'])

    def row(name, metrics):
        values = []
        for key in ('lines', 'branches', 'functions', 'regions'):
            metric = metrics[key]
            values.append(f'{metric["covered"]}/{metric["count"]} ({metric["percent"]:.2f}%)')
        return f'{name:<58} ' + ' '.join(f'{value:>23}' for value in values)

    report = [f'{"File":<58} {"Lines":>23} {"Branches":>23} {"Functions":>23} {"Regions":>23}']
    report.extend(row(item['filename'], item['summary']) for item in mapped['files'])
    report.append(row('TOTAL', mapped['totals']))
    directory.mkdir(parents=True, exist_ok=True)
    (directory / 'report.txt').write_text('\n'.join(report) + '\n')
    (directory / 'summary.json').write_text(json.dumps(baseline, indent=2) + '\n')
    print(f"Coverage report: {directory / 'report.txt'}")
    print(report[0])
    print(report[-1], flush=True)


def coverage(jobs, with_integration):
    cc, cxx, profdata, cov = toolchain()
    signature = hashlib.sha256(verify.run([cxx, '--version']).encode()).hexdigest()
    tree = verify.prepare_build_tree(OUTPUT / 'tree', signature)
    make = ['make', '--no-print-directory', f'-j{jobs}', f'CC={cc}', f'CXX={cxx}',
            f'CFLAGS={verify.CFLAGS.replace("-O2", "-O1")} {INSTRUMENT}',
            f'CXXFLAGS={verify.CXXFLAGS.replace("-O2", "-O1")} {INSTRUMENT}']
    log_path = OUTPUT / 'build.log'
    print(f'Building instrumented native tests. Build log: {log_path}', flush=True)
    with log_path.open('w') as log:
        subprocess.run(make + ['test-prereqs'], cwd=tree, stdout=log, stderr=subprocess.STDOUT, check=True)
    commands = verify.native_commands(tree, jobs, make=make)
    with tempfile.TemporaryDirectory(prefix='profiles-', dir=OUTPUT) as directory:
        temporary = Path(directory)
        unit_dir = temporary / 'unit'
        unit_dir.mkdir()
        if not run_suite(tree, commands, unit_dir, jobs, kind='unit'):
            return 1
        unit = temporary / 'unit.profdata'
        # Fixture main functions must not get credit for the production CLI.
        merge_profiles(profdata, collect_profiles(commands, unit_dir, kind='unit'),
                       unit, remove_main=True)
        write_reports(tree, cov, unit, OUTPUT)
        if with_integration:
            commands = verify.integration_commands(tree, make=make, target='test-coverage-integrations')
            integration_dir = temporary / 'integration'
            integration_dir.mkdir()
            if not run_suite(tree, commands, integration_dir, min(jobs, 4), kind='integration'):
                return 1
            integration = merge_integration(
                profdata, collect_profiles(commands, integration_dir, kind='integration'),
                temporary, production_profile_signature(tree, temporary))
            write_reports(tree, cov, integration, OUTPUT / 'integration')
            combined = temporary / 'combined.profdata'
            merge_profiles(profdata, [unit, integration], combined)
            write_reports(tree, cov, combined, OUTPUT / 'combined')
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jobs', type=int, default=min(os.cpu_count() or 4, 8))
    parser.add_argument('--with-integration', action='store_true')
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    OUTPUT.mkdir(exist_ok=True)
    with (OUTPUT / '.lock').open('a') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            parser.exit(1, 'lint-coverage: another coverage run is active\n')
        directories = [OUTPUT]
        if args.with_integration:
            directories += [OUTPUT / 'integration', OUTPUT / 'combined']
        for directory in directories:
            for name in ('report.txt', 'summary.json'):
                (directory / name).unlink(missing_ok=True)
        try:
            return coverage(args.jobs, args.with_integration)
        except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
            if isinstance(error, subprocess.CalledProcessError) and error.stderr:
                print(error.stderr, file=sys.stderr)
            parser.exit(1, f'lint-coverage: {error}\n')


if __name__ == '__main__':
    raise SystemExit(main())
