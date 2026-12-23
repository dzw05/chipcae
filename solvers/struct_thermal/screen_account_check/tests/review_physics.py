"""Additional analytic probes; existing fixture inputs and goldens stay unchanged."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile

exe, manifest = sys.argv[1:]
cases = json.loads(Path(manifest).read_text())

def probe(item):
    return copy.deepcopy(next(c['fixture'] for c in cases if c['item'] == item))

checks = []
f = probe('robin.series')
f['axes']['x'] = [0, 2]
f['axes']['y'] = [0, 4]
checks.append(('area_robin', f, 'robin.series', dict(B=16, face_T=302, outward=-32), 0))
for name, spots, expected, reject in [
    ('covered_peak', [[1, 2]], 300, 0),
    ('empty_spots', [], 304, 0),
    ('covered_all', [[0, 2]], None, 1),
    ('three_dimensional', [[1, 2, 0, 1, 0, 1]], 300, 0),
]:
    f = probe('readout.outside_spot_peak')
    f['spots'] = spots
    checks.append((name, f, 'readout.outside_spot_peak', expected, reject))
f = probe('affine.side_power')
f['axes']['y'] = [0, 2]
f['axes']['z'] = [0, 4]
checks.append(('area_affine', f, 'affine.side_power', [32, -32, 0, 0, 0, 0], 0))
for item in ['readout.mean', 'readout.new_peak']:
    f = probe(item)
    f['selected_die'] = 'unknown'
    checks.append(('empty_' + item, f, item, None, 1))
f = probe('source.total')
f['native_exit'] = 7
checks.append(('native_exit', f, 'source.total', None, 1))
with tempfile.TemporaryDirectory() as directory:
    for name, f, item, expected, reject in checks:
        f.update(case_id=name, requested_item=item, reference_result=expected)
        path = Path(directory) / (name + '.json')
        path.write_text(json.dumps(f))
        result = subprocess.run([exe, str(path)], capture_output=True, text=True, check=False)
        row = json.loads(result.stdout)['implementation'][0]
        assert result.returncode == reject, (name, row)
        if not reject:
            assert row['actual'] == expected, (name, row)
        else:
            assert row['diagnostic'] == ('validation.native_exit' if name == 'native_exit' else 'POINT_MISSING'), (name, row)
        print('PASS', name)

# Individually finite opposing face powers overflow only after side accumulation.
from acceptance_arrays import fixture
f = fixture(1, 2, 1)
f['equation']['reference'] = 0
for c in f['cells']:
    c['T'] = 0
f['boundary_conditions'][0] = dict(kind='dirichlet', temperature=-(2.0**1021))
f['boundary_conditions'][1] = dict(kind='dirichlet', temperature=2.0**1021)
for b in f['equation']['boundaries']:
    if b['side'] in (1, 2):
        b['diag'] = 4
        b['rhs'] = (-1 if b['side'] == 1 else 1) * 2.0**1023
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / 'overflow.json'
    path.write_text(json.dumps(f))
    result = subprocess.run([exe, str(path)], capture_output=True, text=True, check=False)
    report = json.loads(result.stdout)
    assert result.returncode == 1, report
    assert any(r.get('diagnostic') == 'validation.finite' for r in report['implementation']), report
    print('PASS side_accumulation_overflow')

# Failed executed cases count toward inventory; later suites remain callable.
from run_cases import checked_run
calls = []
def failed_runner(executable, completed):
    completed.append('failed')
    calls.append('failed')
    return 1
def later_runner(executable, completed):
    completed.append('later')
    calls.append('later')
    return 0
assert checked_run(failed_runner, exe, ['failed']) == 1
assert checked_run(later_runner, exe, ['later']) == 0
assert calls == ['failed', 'later']
print('PASS failure_inventory')
