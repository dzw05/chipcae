"""PR 567 R4: review df000997 follow-ups.

MUST-4: version-2 fixtures carrying a probe must report original_hotspot and
enforce readout.method / POINT_MISSING through the same accounting path.
MUST-5: a sub-suite that raises must still yield a structured summary line and
count as a failure instead of escaping as a traceback.
"""
import contextlib
import copy
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from acceptance_arrays import fixture
import run_cases

exe = sys.argv[1]
failures = []


def check(name, ok, detail=''):
    print(('PASS ' if ok else 'FAIL ') + name + ('' if ok else ': ' + detail), flush=True)
    if not ok:
        failures.append(name)


def run(f):
    with tempfile.TemporaryDirectory(prefix='account-r4-') as d:
        path = Path(d) / 'f.json'
        path.write_text(json.dumps(f, allow_nan=False))
        p = subprocess.run([exe, str(path)], capture_output=True, text=True, timeout=5)
    return p.returncode, json.loads(p.stdout)


def diagnostics(report):
    return {r.get('diagnostic') for r in report['implementation'] if r.get('status') == 'FAIL'}


base = fixture()
cell = base['cells'][0]
probe = dict(read_method='cv-cell/1', material_side=cell['die_id'], coordinates=cell['center'])

f = copy.deepcopy(base)
f.update(case_id='r4.probe_hotspot', probe=copy.deepcopy(probe))
_, report = run(f)
got = report.get('quantities', {}).get('original_hotspot')
check('r4.probe_hotspot', got == cell['T'], f'original_hotspot={got!r}, expected={cell["T"]!r}')

f = copy.deepcopy(base)
f.update(case_id='r4.probe_method', probe=dict(probe, read_method='nearest/1'))
rc, report = run(f)
check('r4.probe_method', rc == 1 and 'readout.method' in diagnostics(report),
      f'rc={rc}, diagnostics={sorted(map(str, diagnostics(report)))}')

f = copy.deepcopy(base)
f.update(case_id='r4.probe_missing', probe=dict(probe, coordinates=[9, 9, 9]))
rc, report = run(f)
check('r4.probe_missing', rc == 1 and 'POINT_MISSING' in diagnostics(report),
      f'rc={rc}, diagnostics={sorted(map(str, diagnostics(report)))}')


def crashing(exe, completed):
    completed.append('first')
    raise RuntimeError('injected sub-suite crash')


out = io.StringIO()
try:
    with contextlib.redirect_stdout(out):
        n = run_cases.checked_run(crashing, exe, ['first', 'second'])
    lines = [json.loads(l) for l in out.getvalue().splitlines() if l.startswith('{')]
    ok = n >= 1 and any(l.get('suite_error') for l in lines)
    check('r4.suite_crash_summary', ok, f'returned={n!r}, summary={lines!r}')
except Exception as error:  # the pre-fix harness lets this escape
    check('r4.suite_crash_summary', False, f'escaped {type(error).__name__}: {error}')

print(json.dumps(dict(r4_executed=4, r4_failures=len(failures), skips=0)))
sys.exit(1 if failures else 0)
