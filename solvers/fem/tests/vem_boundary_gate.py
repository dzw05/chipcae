"""Pass actual product-solver norms through the production V&V gate."""
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from tools.vv.real_case_e2e import _check_femvem_linear

run = subprocess.run([sys.argv[1], sys.argv[2]], text=True, capture_output=True)
print(run.stdout, end='')
print(run.stderr, end='', file=sys.stderr)
assert run.returncode == 0, 'real solver boundary preconditions failed'
record = json.loads(next(line.removeprefix('BOUNDARY ') for line in run.stdout.splitlines()
                         if line.startswith('BOUNDARY ')))
events = [
    {'kind': 20, 'rank': 0, 'level': 1, 'message': 'FVM_LINEAR ' + json.dumps({'field': 'thermal', 'pc': 'gamg', 'its': 1, 'residual': 0})},
    {'kind': 20, 'rank': 0, 'level': 1, 'message': 'VEM_LINEAR ' + json.dumps(record)},
    *({'kind': 18, 'solver': solver, 'field': field, 'iterations': 1, 'residual': 0}
      for solver, field in [('fvm.conduction', 'T'), ('fem_vem.solid', 'U')]),
]
ok, notes, diagnostics = _check_femvem_linear(events, 'gamg')
print('V&V gate:', ok, notes, diagnostics)
assert not ok
if sys.argv[2] == 'zero_rhs_named':
    assert any('rhs_norm=0' in note for note in notes)
else:
    assert any('exceeds 1e-12' in note for note in notes)
print('rejected at real_case_e2e._check_femvem_linear; product returned success')
