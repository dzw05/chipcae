"""Check the benchmark timing boundaries against real iterations and dumps."""
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def exercise(bench, directory):
    def run(*options):
        dump = directory / 'run.bin'
        process = subprocess.run([bench, '17', '9', '2', dump, *options],
                                 capture_output=True, text=True, check=True,
                                 env=dict(os.environ, OMP_PROC_BIND='false'))
        fields = dict(word.split('=', 1) for word in process.stdout.split() if '=' in word)
        return fields, process.stderr, dump.read_bytes()

    base, raw, reference = run()
    assert raw, "missing default timing JSON"
    coarse = json.loads(raw)
    assert coarse['timing'] == 'coarse'
    names = {row['stage'] for row in coarse['rows']}
    assert {'package', 'validate', 'assemble', 'hierarchy', 'pcg', 'v_cycle',
            'collect', 'audit', 'write_dump', 'max_element', 'receipt'} <= names
    assert 'pre_red' not in names
    _, raw, dump = run('--timing', 'off')
    assert not raw and dump == reference
    fields, raw, dump = run('--timing', 'fine')
    assert dump == reference
    data = json.loads(raw)
    iterations = int(base['iterations'])
    levels = int(base['levels'])
    assert len(data['levels']) == levels
    assert data['checks'] == data['restarts'] + 1
    assert data['levels'][0]['halo_copy_calls'] > 0

    def row(stage, level=-1):
        return next(r for r in data['rows'] if r['stage'] == stage and r['level'] == level)

    assert [step for step, _ in row('rr')['samples']] == list(range(1, iterations + 2))
    assert row('dot_columns')['calls'] == 3 * iterations + 2 + data['checks']
    assert row('rr')['calls'] == iterations + 1
    assert row('actual')['calls'] == data['checks']
    for name in ('step', 'v_cycle', 'rho', 'direction', 'Ap', 'denom', 'update'):
        assert row(name)['calls'] == iterations
    assert math.isclose(row('Ap')['median_s'], float(fields['median_apply_s']))
    assert row('collect_copy')['calls'] == 7
    for level in range(levels):
        assert row('build', level)['calls'] == 1
        assert row('grid', level)['calls'] == 1
        assert row('clear', level)['calls'] == iterations
    for level in range(levels - 1):
        for name in ('pre_red', 'pre_black', 'residual', 'restrict', 'prolong',
                     'filter_down', 'filter_up', 'post_black', 'post_red'):
            assert row(name, level)['calls'] == iterations
    assert row('coarse_solve', levels - 1)['calls'] == iterations
    own = sum(row('cycle_self', level)['total_s'] for level in range(levels))
    assert math.isclose(own + data['v_gap_s'], row('v_cycle')['total_s'])
    assert 0 <= data['v_gap_s'] <= row('v_cycle')['total_s']
    assert math.isclose(row('package')['total_s'] + row('solve')['total_s']
                        + data['through_gap_s'], float(fields['through_audit_s']))
    _, raw, _ = run('--power-W', '0', '--timing', 'fine')
    zero = json.loads(raw)
    assert zero['checks'] == 1 and zero['iterations'] == 0
    assert not any(r['stage'] == 'v_cycle' for r in zero['rows'])


with tempfile.TemporaryDirectory() as tmp:
    exercise(sys.argv[1], Path(tmp))
