"""Pass actual product-solver norms through the production V&V gate."""
import json
import re
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from tools.vv.real_case_e2e import _check_femvem_linear

synthetic_gate = sys.argv[2] == 'gate_boundary_synthetic'
if synthetic_gate:
    record = dict(reason=2, rhs_norm=1., residual_norm=1e-12,
                  iterations=1, pc_requested='gamg', pc_used='gamg')
else:
    run = subprocess.run([sys.argv[1], sys.argv[2]], text=True, capture_output=True)
    print(run.stdout, end='')
    print(run.stderr, end='', file=sys.stderr)
    assert run.returncode == 0, 'real solver boundary preconditions failed'
    record = json.loads(next(line.removeprefix('BOUNDARY ') for line in run.stdout.splitlines()
                             if line.startswith('BOUNDARY ')))
    if sys.argv[2] == 'restart_budget_exhausted':
        match = re.search(r'RESTART_DIAG budget=(\d+) restarts=(\d+) iterations=(\d+)', run.stdout)
        assert match, 'missing real restart diagnostics'
        budget, restarts, iterations = map(int, match.groups())
        assert budget > 0 and restarts == budget, (budget, restarts)
        assert iterations >= restarts and iterations == record['iterations']
        assert record['residual_norm'] / record['rhs_norm'] > 1e-12
events = [
    {'kind': 20, 'rank': 0, 'level': 1, 'message': 'FVM_LINEAR ' + json.dumps({'field': 'thermal', 'pc': 'gamg', 'its': 1, 'residual': 0})},
    {'kind': 20, 'rank': 0, 'level': 1, 'message': 'VEM_LINEAR ' + json.dumps(record)},
    {'kind': 18, 'solver': 'fvm.conduction', 'field': 'T', 'iterations': 1, 'residual': 0},
    {'kind': 18, 'solver': 'fem_vem.solid', 'field': 'U',
     'iterations': record['iterations'], 'residual': record['residual_norm']},
]
if synthetic_gate:
    for ratio, expected in [(1e-12 * (1 + 1e-9), False),
                            (1e-12, True), (1e-12 * (1 - 1e-9), True)]:
        record['residual_norm'] = ratio
        events[1]['message'] = 'VEM_LINEAR ' + json.dumps(record)
        events[3]['residual'] = ratio
        ok, notes, diagnostics = _check_femvem_linear(events, 'gamg')
        print('gate_boundary_synthetic:', ratio, ok, notes)
        assert ok == expected, (ratio, ok, notes)
        if not expected:
            assert any('exceeds 1e-12' in note for note in notes)
        else:
            assert notes == []
    sys.exit(0)
ok, notes, diagnostics = _check_femvem_linear(events, 'gamg')
print('V&V gate:', ok, notes, diagnostics)
assert not ok
if sys.argv[2] == 'zero_rhs_named':
    assert any('rhs_norm=0' in note for note in notes)
else:
    assert any('exceeds 1e-12' in note for note in notes)
print('rejected at real_case_e2e._check_femvem_linear; product returned success')
