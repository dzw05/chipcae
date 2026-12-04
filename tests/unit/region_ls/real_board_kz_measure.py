"""Reproducible acceptance measurement; no real-board data is stored in the repo."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shlex
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from preview_event_stream import read_events


def positive(value):
    result = int(value)
    if result < 1:
        raise argparse.ArgumentTypeError('must be positive')
    return result


def parser():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--preview', type=Path, required=True)
    p.add_argument('--stack', type=Path, required=True)
    p.add_argument('--stack-sha256', required=True)
    p.add_argument('--out', type=Path, required=True)
    p.add_argument('--nx', type=positive, default=56)
    p.add_argument('--ny', type=positive, default=44)
    p.add_argument('--levels', type=int, default=0)
    p.add_argument('--max-ratio', type=float, default=100)
    p.add_argument('--cell-budget', type=positive, default=200000)
    p.add_argument('--min-elems-per-layer', type=positive, default=4)
    p.add_argument('--kz-min', type=positive, default=4)
    p.add_argument('--mpiexec')
    p.add_argument('--np', type=positive)
    return p


def measure(args):
    def skip(reason):
        print(f'REAL_BOARD SKIP reason={reason}', flush=True)
        return 77

    if not args.stack.is_file():
        return skip('stack-missing')
    raw = args.stack.read_bytes()
    if hashlib.sha256(raw).hexdigest() != args.stack_sha256.lower():
        return skip('stack-sha256-mismatch')
    available = 'na'
    ranks = args.np if args.mpiexec else 1
    if sys.platform.startswith('linux'):
        try:
            match = re.search(r'^MemAvailable:\s+(\d+)\s+kB$',
                              Path('/proc/meminfo').read_text(), re.MULTILINE)
            if not match:
                return skip('MemAvailable-unavailable')
            available = int(match[1])
        except OSError:
            return skip('MemAvailable-unavailable')
        if available < 4194304:
            return skip(f'MemAvailable={available}kB<4194304kB')
    elif sys.platform == 'darwin':
        if os.environ.get('CHIPCAE_MAC_RUNNER') != '1':
            return skip('not-mac-runner')
        if ranks > 1:
            return skip('macos-mpi-measurement-unsupported')
    else:
        return skip('unsupported-platform')

    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    events_path = out / 'events.jsonl'
    events_path.unlink(missing_ok=True)
    for stale in out.glob('rss.*'):
        stale.unlink()
    preview_args = [str(args.stack.resolve()), '-o', str(out / 'grid'),
                    '--events-file', str(events_path)]
    for flag, val in (('nx', args.nx), ('ny', args.ny), ('levels', args.levels),
                      ('max-ratio', args.max_ratio), ('cell-budget', args.cell_budget),
                      ('min-elems-per-layer', args.min_elems_per_layer), ('kz-min', args.kz_min)):
        preview_args.extend(['--' + flag, str(val)])
    preview = str(args.preview.resolve())
    if sys.platform == 'darwin':
        command = ['/usr/bin/time', '-l', preview, *preview_args]
    elif args.mpiexec:
        command = [args.mpiexec, '-n', str(ranks), '/bin/sh', '-c',
                   'exec /usr/bin/time -f %M -o "$0/rss.${OMPI_COMM_WORLD_RANK:?}" "$@"',
                   str(out), preview, *preview_args]
    else:
        command = ['/usr/bin/time', '-f', '%M', '-o', str(out / 'rss.0'), preview, *preview_args]
    (out / 'command.json').write_text(json.dumps(command, ensure_ascii=False) + '\n', encoding='utf-8')
    (out / 'command.txt').write_text(shlex.join(command) + '\n', encoding='utf-8')
    env = dict(os.environ, OMPI_ALLOW_RUN_AS_ROOT='1', OMPI_ALLOW_RUN_AS_ROOT_CONFIRM='1')
    start = time.monotonic()
    # Byte captures preserve the MPI launcher and time output exactly.
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
    wall = time.monotonic() - start
    (out / 'stdout').write_bytes(result.stdout)
    (out / 'stderr').write_bytes(result.stderr)
    (out / 'exit-code').write_text(str(result.returncode) + '\n', encoding='utf-8')
    events = read_events(events_path)
    terminal = [e for e in events if e.get('stage') in ('success', 'error')]
    if len(terminal) != 1 or events[-1] != terminal[0]:
        raise ValueError('expected one terminal event at EOF')
    summary = terminal[0]
    if summary['stage'] != ('success' if result.returncode == 0 else 'error'):
        raise ValueError('terminal event contradicts process exit')
    if result.returncode:
        sys.stdout.buffer.write(events_path.read_bytes().rsplit(b'\n', 2)[-2] + b'\n')
        sys.stdout.buffer.flush()
        raise ValueError(f'preview-exit={result.returncode}')
    if sys.platform == 'darwin':
        matches = re.findall(rb'^\s*(\d+)\s+peak memory footprint$', result.stderr, re.MULTILINE)
        if len(matches) != 1:
            raise ValueError('missing or ambiguous peak memory footprint')
        rss = [int(matches[0]) / 1024**2]
        (out / 'rss.macos').write_text(str(int(matches[0])) + '\n', encoding='utf-8')
    else:
        expected = {f'rss.{rank}' for rank in range(ranks)}
        if {p.name for p in out.glob('rss.*')} != expected:
            raise ValueError(f'expected exactly {ranks} rank RSS artifacts')
        rss = []
        for rank in range(ranks):
            lines = (out / f'rss.{rank}').read_text(encoding='utf-8').splitlines()
            if not lines or not re.fullmatch(r'[0-9]+', lines[-1]) or int(lines[-1]) <= 0:
                raise ValueError(f'invalid RSS rank={rank}')
            rss.append(int(lines[-1]) / 1024)
    peak = sum(rss)
    stack = json.loads(raw)
    layer_kz = summary.get('layer_kz')
    if not isinstance(layer_kz, dict) or list(layer_kz) != [l['name'] for l in stack['layers']]:
        raise ValueError('missing or incorrectly ordered layer_kz')
    if summary.get('kz_min') != args.kz_min:
        raise ValueError('reported floor differs from requested floor')
    for layer, count in zip(stack['layers'], layer_kz.values()):
        if (type(count) is not int or count < args.kz_min or
                count != max(layer.get('n_elem_min', 1), args.min_elems_per_layer)):
            raise ValueError('invalid layer count or silent change to requested counts')
    if sum(layer_kz.values()) != summary.get('nz'):
        raise ValueError('layer counts do not sum to nz')
    for key in ('nz', 'cell_count', 'padded_cells'):
        if type(summary.get(key)) is not int or summary[key] < (0 if key == 'padded_cells' else 1):
            raise ValueError(f'invalid {key}')
    if peak > 15360:
        raise ValueError(f'peak_mib={peak:.6f}>15360')
    load = ','.join(f'{x:.3f}' for x in os.getloadavg())
    print(f"REAL_BOARD PASS kz_min={min(layer_kz.values())} nz={summary['nz']}"
          f" cell_count={summary['cell_count']} padded_cells={summary['padded_cells']}"
          f' layer_kz={json.dumps(layer_kz, ensure_ascii=False, separators=(",", ":"))}'
          f' peak_mib={peak:.6f} max_rank_mib={max(rss):.6f} wall_s={wall:.6f}'
          f' cap_mib=15360 host={platform.node()} uname={platform.platform()}'
          f' load={load} mem_available_kb={available}', flush=True)
    return 0


def main():
    p = parser()
    args = p.parse_args()
    if args.mpiexec and args.np is None:
        p.error('--np is required with --mpiexec')
    if args.np is not None and not args.mpiexec:
        p.error('--np requires --mpiexec')
    try:
        return measure(args)
    except (OSError, ValueError, AssertionError, TypeError, KeyError) as error:
        print(f'REAL_BOARD FAIL reason={error}', flush=True)
        return 1


if __name__ == '__main__':
    sys.exit(main())
