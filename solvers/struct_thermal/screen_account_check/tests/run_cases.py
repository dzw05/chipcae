"""All cases execute even when earlier assertions fail. No skip or xfail path."""
# Every entry point importing the shared acceptance helpers must preserve assertions.
if not __debug__:
    raise RuntimeError("acceptance requires Python assertions enabled; disable optimization")

import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time


def exact(actual, expected):
    if type(expected) is float:
        return type(actual) in (int, float) and math.isfinite(actual) and struct.pack('<d', actual) == struct.pack('<d', expected)
    if isinstance(expected, list):
        return isinstance(actual, list) and len(actual) == len(expected) and all(exact(a,b) for a,b in zip(actual,expected))
    if isinstance(expected, dict):
        return isinstance(actual, dict) and actual.keys() == expected.keys() and all(exact(actual[k],v) for k,v in expected.items())
    return type(actual) is type(expected) and actual == expected


def assert_nonempty_mutation(f):
    """Compare each historical supplied column with its uncorrupted counterpart."""
    m = f['mutation']
    key, value = m['field'], m['value']
    original = {
        'die_ids': [c['die_id'] for c in f['cells']],
        'cell_ids': [c['cell_id'] for c in f['cells']],
        'Q': [c['Q'] for c in f['cells']],
        'source_die_ids': [s['die_id'] for s in f['sources']],
        'load_moment': [sum(c['Q']*c['center'][d] for c in f['cells']) for d in range(3)],
        'rhs': f['equation']['rhs'], 'reference': f['equation']['reference'],
        'reported_peak': max(c['T'] for c in f['cells']),
        'volume': f['cells'][0]['volume'], 'face_outward': [4, -4],
        'internal_outward': [4, -4], 'cell_balance': [0]*len(f['cells']),
        'layers': [0], 'T_bits': struct.pack('>d', f['cells'][0]['T']).hex(),
        'dimensions': [len(f['axes'][a])-1 for a in ['x','y','z']],
        'dof_cv': list(range(len(f['cells']))), 'index_values': [4, 8],
        'gx_W_K': [2, 0],
    }
    baseline = original[key] if key in original else f[key]
    assert value != baseline, 'empty rejection mutation: '+key


def checked_run(runner, exe, required):
    from harness_integrity import inventory
    completed = []
    try:
        failures = runner(exe, completed)
    except Exception as error:  # a crashing suite must still yield a summary and count as failed
        print(json.dumps(dict(suite=getattr(runner, '__module__', '?'),
                              suite_error=f'{type(error).__name__}: {error}',
                              completed=len(completed), required=len(required))), flush=True)
        return max(1, len(set(required) - set(completed)))
    inventory(required, completed)
    assert type(failures) is int and failures >= 0
    return failures


def main():
    from harness_integrity import inventory, validate_row, self_checks
    self_checks()
    exe, manifest = sys.argv[1:]
    cases = json.loads(Path(manifest).read_text())
    ids = [c['case_id'] for c in cases]
    required = json.loads(Path(__file__).with_name('required_cases.json').read_text())
    if set(ids) != set(required) or len(set(ids)) != len(ids):
        raise AssertionError('empty or duplicate acceptance inventory')
    inventory(required, ids)
    executed = []
    failures = []
    started = time.monotonic()
    exchanged = 0
    with tempfile.TemporaryDirectory(prefix='account-acceptance-') as directory:
        for case in cases:
            name = case['case_id']
            if case['reject']:
                assert_nonempty_mutation(case['fixture'])
            fixture = dict(case['fixture'], requested_item=case['item'], case_id=name, reference_result=case['expected'])
            path = Path(directory) / (name+'.json')
            data = json.dumps(fixture, allow_nan=False)
            path.write_text(data)
            before = time.monotonic()
            try:
                result = subprocess.run([exe, str(path)], text=True, capture_output=True, timeout=5)
                exchanged += len(data.encode()) + len(result.stdout.encode()) + len(result.stderr.encode())
                report = json.loads(result.stdout)
                assert result.returncode == (1 if case['reject'] else 0), f'exit={result.returncode}; expected rejection={case["reject"]}'
                assert report['solver_calls'] == 0, 'offline check launched solver'
                assert report['eligible'] is False and report['retain_baseline'] is True
                rows = report['implementation'] + report['engineering']
                row_ids = [row['case_id'] for row in rows]
                assert len(row_ids) == len(set(row_ids)), 'duplicate report rows'
                matches = [row for row in rows if row['case_id'] == name]
                assert len(matches) == 1, f'missing accounting result {name}: {report.get("missing_reason", "no reason")}'
                row = matches[0]
                assert set(['case_id','expected','actual','status','missing_reason']) <= row.keys()
                assert exact(row['expected'], case['expected']), 'checker changed independent oracle'
                assert exact(row['actual'], case['expected']), f'actual={row["actual"]!r}; expected={case["expected"]!r}'
                if name.startswith('evidence.'):
                    assert row in report['engineering'] and row['status'] == 'UNVERIFIED'
                    assert row['missing_reason'] and row.get('owner') == 'Zhiwei'
                else:
                    assert row in report['implementation'] and row['status'] == ('FAIL' if case['reject'] else 'PASS')
                if case['reject']:
                    assert row.get('diagnostic') == case['item'], 'wrong rejection item'
                validate_row(report,name,case['expected'],case['item'] if case['reject'] else None,name.startswith('evidence.'))
                print(f'PASS {name}')
            except (AssertionError, KeyError, ValueError, subprocess.TimeoutExpired) as error:
                failures.append(name)
                print(f'FAIL {name}: {error}', flush=True)
            finally:
                executed.append(name)
                print(f'COST {name} wall_s={time.monotonic()-before:.6f}')
    inventory(required, executed)
    print(json.dumps(dict(executed=len(executed), failures=len(failures), skips=0,
                          wall_s=time.monotonic()-started, exchange_bytes=exchanged,
                          process_tree_RSS_PSS='UNVERIFIED', production_cost='UNVERIFIED',
                          retain_baseline=True, eligible=False)))
    from acceptance_extended import run
    extended_required = json.loads(Path(__file__).with_name('required_extended.json').read_text())
    extended_required += ['regression.truncated_spot', 'regression.residual_recorded_conductance',
                          'regression.topology.coherent', 'regression.topology.old_constants']
    extended_failures = checked_run(run, exe, extended_required)
    from acceptance_arrays import run as run_arrays
    arrays_required = json.loads(Path(__file__).with_name('required_arrays.json').read_text())
    arrays_required += ['regression.block_source_reference', 'regression.mean_sum',
                        'regression.mean_product', 'regression.mean_finite']
    arrays_failures = checked_run(run_arrays, exe, arrays_required)
    from acceptance_io import run as run_io
    io_failures = checked_run(run_io, exe, ['no_arg', 'missing', 'directory', 'symlink',
                                              'malformed', 'nonfinite'])
    return 1 if failures or extended_failures or arrays_failures or io_failures else 0


if __name__ == '__main__':
    sys.exit(main())
