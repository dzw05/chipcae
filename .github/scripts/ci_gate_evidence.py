#!/usr/bin/env python3
"""Write same-run gate evidence and enforce exact selections using the comparator parser."""
import argparse
import json
import os
from pathlib import Path
import time

from ci_skip_compare import FVM, read_job, read_names


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('prepare', 'selection', 'finish'))
    parser.add_argument('job')
    parser.add_argument('directory', type=Path)
    parser.add_argument('--selection', type=Path)
    parser.add_argument('--exclude-fvm', action='store_true')
    parser.add_argument('--timings', type=Path, help='Shared phase/total timing file')
    args = parser.parse_args()
    folder = args.directory
    registry = json.loads(Path(__file__).with_name('ci_skip_jobs.json').read_text())
    required = {r['name'] for r in registry['tests'] if r['wired'] and r['job'] == args.job}
    if args.job == 'petsc-fvm-gate':
        required |= FVM
    if args.exclude_fvm:
        required -= FVM
    if args.action == 'prepare':
        folder.mkdir(parents=True, exist_ok=True)
        metadata = {k: os.environ[v] for k, v in (
            ('job_id', 'GITHUB_JOB'), ('sha', 'GITHUB_SHA'), ('run_id', 'GITHUB_RUN_ID'),
            ('run_attempt', 'GITHUB_RUN_ATTEMPT'))}
        if metadata['job_id'] != args.job:
            raise SystemExit('GITHUB_JOB differs from assigned gate')
        (folder / 'metadata.json').write_text(json.dumps(metadata, indent=2) + '\n')
        (folder / 'required-names.txt').write_text(''.join(n + '\n' for n in sorted(required)))
        (folder / 'started.txt').write_text(str(time.time_ns()))
        return
    if args.action == 'selection':
        data = json.loads(args.selection.read_text())
        names = [t['name'] for t in data['tests']]
        if len(names) != len(required) or set(names) != required:
            raise SystemExit(f'Selection mismatch: expected={sorted(required)}, actual={names}')
        print(f'{args.job}: exact selection of {len(names)} names verified')
        return
    elapsed = (time.time_ns() - int((folder / 'started.txt').read_text())) / 1e9
    with (args.timings or folder / 'timings.txt').open('a') as stream:
        stream.write(f'Total wall: seconds={elapsed:.3f}\n')
    data, roots = read_job([folder], args.job)
    passed = set(data['R'])
    (folder / 'coverage-names.txt').write_text(''.join(n + '\n' for n in sorted(passed)))
    if args.job == 'build-test':
        return
    if read_names(folder / 'required-names.txt', 'passed') != required:
        raise SystemExit('Required-name copy differs from current registry')
    cases = [row for row in data['records']]
    invalid_elements = any(list(root.iter(tag)) for root in roots.values()
                           for tag in ('skipped', 'failure', 'error'))
    if (passed != required or len(cases) != len(required) or invalid_elements or data['U']
            or data['failures'] or data['inconsistent']):
        raise SystemExit(f'{args.job}: exact required/R mismatch or nonpassing case: '
                         f'missing={sorted(required-passed)}, extra={sorted(passed-required)}; '
                         f'S={data["S"]}, U={data["U"]}, failures={data["failures"]}')
    print(f'{args.job}: required=R ({len(required)}), Skipped=Disabled=failure=error=0')


if __name__ == '__main__':
    main()
