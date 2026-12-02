#!/usr/bin/env python3
"""Measure native production code exercised by the Makefile's C++ tests."""

import argparse
import concurrent.futures
import fcntl
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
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


def run_suite(tree, commands, profiles, jobs):
    logs = OUTPUT / 'logs'
    logs.mkdir(exist_ok=True)

    def run_test(item):
        index, command = item
        log_path = logs / f'{index:03d}-{Path(command[0]).name}.log'
        with log_path.open('w') as log:
            env = {**os.environ, 'LLVM_PROFILE_FILE': str(profiles / f'{index}-%p.profraw')}
            try:
                code = subprocess.run(command, cwd=tree, env=env, stdout=log, stderr=subprocess.STDOUT,
                                      timeout=verify.UNIT_TIMEOUT_SECONDS).returncode
            except subprocess.TimeoutExpired:
                code = 124
        return command, code, log_path

    failures = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for command, code, log in pool.map(run_test, enumerate(commands, 1)):
            if code:
                failures += 1
                print(f'FAIL ({code}) {shlex.join(command)}; see {log}', file=sys.stderr, flush=True)
    print(f'{len(commands) - failures}/{len(commands)} C++ test commands passed', flush=True)
    return not failures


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


def write_reports(tree, cov, profile):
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
    (OUTPUT / 'report.txt').write_text('\n'.join(report) + '\n')
    (OUTPUT / 'summary.json').write_text(json.dumps(baseline, indent=2) + '\n')
    print(report[0])
    print(report[-1])


def coverage(jobs):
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
    with tempfile.TemporaryDirectory(prefix='profiles-', dir=OUTPUT) as temporary:
        profiles = Path(temporary)
        if not run_suite(tree, commands, profiles, jobs):
            return 1
        raw_profiles = sorted(profiles.glob('*.profraw'))
        profiled_tests = {int(path.name.split('-', 1)[0]) for path in raw_profiles}
        missing = [shlex.join(command) for index, command in enumerate(commands, 1)
                   if index not in profiled_tests]
        if missing:
            raise RuntimeError('missing coverage profiles for: ' + ', '.join(missing))
        # Test executables each define main. LLVM's function name and hash
        # can coincide with the node's entry point and falsely credit it.
        records = subprocess.check_output(
            [profdata, 'merge', '--text', *raw_profiles, '-o', '-'], text=True)
        filtered = profiles / 'units.txt'
        filtered.write_text('\n\n'.join(
            record for record in records.split('\n\n') if not record.startswith('main\n')))
        merged = profiles / 'units.profdata'
        subprocess.run([profdata, 'merge', filtered, '-o', merged], check=True)
        write_reports(tree, cov, merged)
    print(f'Coverage reports: {OUTPUT / "report.txt"}, {OUTPUT / "summary.json"}')
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jobs', type=int, default=min(os.cpu_count() or 4, 8))
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    OUTPUT.mkdir(exist_ok=True)
    with (OUTPUT / '.lock').open('a') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            parser.exit(1, 'lint-coverage: another coverage run is active\n')
        for name in ('report.txt', 'summary.json'):
            (OUTPUT / name).unlink(missing_ok=True)
        try:
            return coverage(args.jobs)
        except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
            if isinstance(error, subprocess.CalledProcessError) and error.stderr:
                print(error.stderr, file=sys.stderr)
            parser.exit(1, f'lint-coverage: {error}\n')


if __name__ == '__main__':
    raise SystemExit(main())
