"""Catch duplicate FEM direct matrix storage and missing route diagnostics.

The 20x20 no-region proxy must finish within 450 MiB of external peak RSS.
Only one solver executable is needed; fixtures and wait4 measurement come from
the PieceUnion acceptance driver, with its materials, loads and rtol unchanged.
"""
import argparse
import importlib.util
import math
from pathlib import Path
import re
import resource
import tempfile


SOURCE = Path(__file__).resolve().parents[2]
RSS_LIMIT_KIB = 450 * 1024
# A safety cap, separate from the RSS assertion, lets the unfixed baseline exit.
ADDRESS_SPACE_LIMIT = 8 * 1024**3
KEYS = ('direct_factor', 'ordering', 'factor_nnz', 'peak_rss_kib')


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def guard(executable, evidence_dir, have_metis=True):
    region_union = load_module(
        'fem_memory_region_union', SOURCE / 'tests/solve/test_region_piece_union.py')
    event_util = load_module(
        'fem_memory_events', SOURCE / 'tests/integration/fvm_case_e2e/fvm_case_util.py')
    run_process = region_union.region_union_run_process
    processes = []

    def measured_process(command, timeout, env):
        env = dict(env, CHIPCAE_DIRECT_BACKEND='auto', CHIPCAE_K1_STOP='legacy',
                   OMP_NUM_THREADS='1', OPENBLAS_NUM_THREADS='1')
        # The direct child inherits this soft limit; restore the driver afterwards.
        limits = resource.getrlimit(resource.RLIMIT_AS)
        cap = min([ADDRESS_SPACE_LIMIT] + [v for v in limits if v != resource.RLIM_INFINITY])
        resource.setrlimit(resource.RLIMIT_AS, (cap, limits[1]))
        try:
            result = run_process(command, timeout, env)
        finally:
            resource.setrlimit(resource.RLIMIT_AS, limits)
        processes.append(result)
        return result

    failures = []

    def check(condition, message):
        if not condition:
            failures.append(message)

    with tempfile.TemporaryDirectory(prefix='chipcae-fem-direct-memory-') as temporary:
        root = Path(temporary)
        acceptance = region_union.Acceptance(root, executable, 'mpiexec')
        acceptance.case['mesh'].update(nx=20, ny=20)
        if evidence_dir is not None:
            acceptance.evidence = evidence_dir
        region_union.region_union_run_process = measured_process
        try:
            output = acceptance.run('no-region', None, ranks=1, family='fem')
        finally:
            region_union.region_union_run_process = run_process

        check(len(processes) == 1, f'expected one solver process, got {len(processes)}')
        result = processes[0]
        check(result.returncode == 0, f'solver exit code: {result.returncode}')
        rss = result.peak_rss_kib  # Already normalized for Linux/macOS by the shared driver.
        check(isinstance(rss, int) and rss > 0,
              f'external wait4 peak_rss_kib must be available and positive, got {rss!r}')
        if isinstance(rss, int):
            check(rss <= RSS_LIMIT_KIB,
                  f'external peak_rss_kib={rss} exceeds {RSS_LIMIT_KIB} KiB (450 MiB)')

        events = event_util.decode_events((root / 'no-region/out/events.bin').read_bytes())
        for field in ('T', 'U'):
            lines = [event['text'] for event in events
                     if event['kind'] == 20 and event['rank'] == 0
                     and event['text'].startswith(field + ' assembly_seconds=')]
            check(len(lines) == 1,
                  f'expected exactly one rank 0 {field} timing LogLine, got {len(lines)}')
            for line in lines:
                print(f'rank=0 timing: {line}', flush=True)
                values = {}
                for key in KEYS:
                    # Match whole whitespace-delimited fields, rejecting empty or joined values.
                    matches = re.findall(rf'(?<!\S){key}=([^\s=]+)(?!\S)', line)
                    check(len(matches) == 1,
                          f'{field} timing requires one complete {key}=value field: {line}')
                    if len(matches) == 1:
                        values[key] = matches[0]
                if 'direct_factor' in values:
                    check(values['direct_factor'] in ('supernodal_cholesky', 'petsc_lu'),
                          f'{field} invalid direct_factor: {values["direct_factor"]}')
                if 'ordering' in values:
                    check(values['ordering'] in ('metis_nd', 'petsc_nd'),
                          f'{field} invalid ordering: {values["ordering"]}')
                for key in ('factor_nnz', 'peak_rss_kib'):
                    if key in values:
                        check(re.fullmatch(r'[1-9][0-9]*', values[key]) is not None,
                              f'{field} {key} must be a positive integer: {values[key]!r}')
                if field == 'U':
                    for key, expected in (('direct_factor', 'supernodal_cholesky'),
                                          ('ordering', 'metis_nd' if have_metis else 'petsc_nd')):
                        if key in values:
                            check(values[key] == expected,
                                  f'U expected {key}={expected}, got {values[key]!r}')

        summary = output[0]
        for name in ('T_max', 'warpage_pv'):
            check(name in summary and math.isfinite(summary[name]),
                  f'{name} must be finite: {summary.get(name)!r}')
        check(summary.get('warpage_pv', 0) > 0,
              f'warpage_pv must be positive: {summary.get("warpage_pv")!r}')

    assert not failures, 'FEM direct memory acceptance failed:\n' + '\n'.join(failures)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('executable')
    parser.add_argument('--evidence-dir', type=Path)
    parser.add_argument('--have-metis', type=int, choices=(0, 1), default=1,
                        help='require METIS ND when available, otherwise require PETSc ND')
    args = parser.parse_args()
    guard(str(Path(args.executable).resolve()), args.evidence_dir, bool(args.have_metis))
