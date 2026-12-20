"""All cases execute even when earlier assertions fail. No skip or xfail path."""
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


def main():
    exe, manifest = sys.argv[1:]
    cases = json.loads(Path(manifest).read_text())
    ids = [c['case_id'] for c in cases]
    required = json.loads(Path(__file__).with_name('required_cases.json').read_text())
    if set(ids) != set(required) or len(set(ids)) != len(ids):
        raise AssertionError('empty or duplicate acceptance inventory')
    failures = []
    started = time.monotonic()
    exchanged = 0
    with tempfile.TemporaryDirectory(prefix='account-acceptance-') as directory:
        for case in cases:
            name = case['case_id']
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
                    assert row in report['implementation'] and row['status'] == 'PASS'
                if case['reject']:
                    assert row.get('diagnostic') == case['item'], 'wrong rejection item'
                print(f'PASS {name}')
            except (AssertionError, KeyError, ValueError, subprocess.TimeoutExpired) as error:
                failures.append(name)
                print(f'FAIL {name}: {error}', flush=True)
            finally:
                print(f'COST {name} wall_s={time.monotonic()-before:.6f}')
    print(json.dumps(dict(executed=len(ids), failures=len(failures), skips=0,
                          wall_s=time.monotonic()-started, exchange_bytes=exchanged,
                          process_tree_RSS_PSS='UNVERIFIED', production_cost='UNVERIFIED',
                          retain_baseline=True, eligible=False)))
    from acceptance_extended import run
    extended_failures = run(exe)
    return 1 if failures or extended_failures else 0


if __name__ == '__main__':
    sys.exit(main())
