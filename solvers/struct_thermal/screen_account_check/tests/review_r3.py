"""PR 567 R3: independent dyadic geometry and rejection regressions."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from acceptance_arrays import fixture
from acceptance_extended import physical

exe = sys.argv[1]
checks = []
f = fixture()
f['die_ids'] = ['A', 'B']
f['blocks'][0]['bounds'][1] = 1
f['blocks'].append(dict(f['blocks'][0], block_id=1, die_id='B', bounds=[1, 2, 0, 1, 0, 1]))
f['cells'][1].update(block_id=1, die_id='B')
f['sources'] = [dict(source_id='S', die_id='B', kind='spot', power=0, bounds=[1, 2, 0, 1, 0, 1])]
f['source_parts'] = [dict(source=0, cv=1, volume=1, power=0, geometry_moment=[0, 0, 0], load_moment=[0, 0, 0])]
f['blocks'][0]['source_id'] = 0
checks.append(('wrong_die_reference', copy.deepcopy(f), 'validation.reference', None))
f['blocks'][0]['source_id'] = -1
checks.append(('same_die_coverage', copy.deepcopy(f), None, None))
f['sources'][0]['bounds'][0] = .5
checks.append(('cross_die_source', copy.deepcopy(f), 'validation.source', None))
for name, bounds, gm, lm in [
    ('second_cell', [1, 1.5, 0, 1, 0, 1], [1.25, .5, .5], [1.5, .5, .5]),
    ('cross_cell', [.5, 1.25, 0, 1, 0, 1], [2.625, 1.5, 1.5], [2.5, 1.5, 1.5]),
]:
    f = physical()
    power = 1 if name == 'second_cell' else 3
    f.update(requested_item='eccentric.moments', spot=dict(bounds=bounds, power=power),
             reference_result=dict(geometry=gm, load=lm))
    checks.append((name, f, None, dict(geometry=gm, load=lm)))
for name, edit, diagnostic in [
    ('evidence_native_exit', dict(native_exit=7), 'validation.native_exit'),
    ('evidence_bad_units', dict(units=dict(length='mm', power='W', temperature='K', conductivity='W/(m*K)')), 'UNIT_MISMATCH'),
]:
    f = physical()
    f.update(requested_item='evidence.integration', missing_evidence='real integration', **edit)
    checks.append((name, f, diagnostic, None))
failed = 0
with tempfile.TemporaryDirectory() as directory:
    for name, f, diagnostic, expected in checks:
        f['case_id'] = name
        if f['schema'].endswith('/2'):
            f['reference_result'] = 'REJECT' if diagnostic else 0
        path = Path(directory) / (name + '.json')
        path.write_text(json.dumps(f))
        result = subprocess.run([exe, str(path)], capture_output=True, text=True, check=False)
        report = json.loads(result.stdout)
        rows = report['implementation']
        ok = result.returncode == int(diagnostic is not None)
        if diagnostic:
            ok &= any(r.get('status') == 'FAIL' and r.get('diagnostic') == diagnostic for r in rows)
            if name.startswith('evidence_'):
                ok &= any(r['status'] == 'UNVERIFIED' for r in report['engineering'])
        elif expected is not None:
            ok &= rows[0]['actual'] == expected
        if not ok:
            failed += 1
            print('FAIL', name, result.returncode, report)
        else:
            print('PASS', name)
assert failed == 0, failed
