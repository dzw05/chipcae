"""Fixture parsing regressions independent of material extraction and solving."""
import copy
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile

spec = importlib.util.spec_from_file_location('generate', Path(__file__).parents[1] / 'fixtures/generate.py')
generate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(generate)
cases = dict(generate.generate_fixtures())
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / 'fixture.json'

    def run(case, expected=None):
        path.write_text(json.dumps(case), encoding='utf-8')
        result = subprocess.run([sys.argv[1], '--fixture-info', str(path)], capture_output=True, text=True)
        if expected is None:
            assert result.returncode != 0 and result.stderr.strip(), result
        else:
            assert result.returncode == 0, result.stderr
            assert json.loads(result.stdout) == expected, result.stdout

    for name, case in cases.items():
        info = {'gap': [0, 0], 'shift': 0}
        if case['normal'] == 'x' and len(case['layers'][0]['polygons_dbu']) == 2:
            bounds = sorted((min(p[0] for p in ring), max(p[0] for p in ring))
                            for ring in case['layers'][0]['polygons_dbu'])
            info['gap'] = [bounds[0][1], bounds[1][0]]
        if case['normal'] == 'z' and case['revision'] == 'after':
            info['shift'] = 24
        run(case, info)
        permuted = copy.deepcopy(case)
        for layer in permuted['layers']:
            layer['polygons_dbu'].reverse()
            layer['polygons_dbu'] = [ring[1:] + ring[:1] for ring in layer['polygons_dbu']]
            for ring in layer['polygons_dbu']:
                ring.reverse()
        run(permuted, info)
    invalid = copy.deepcopy(cases['inside_before.json'])
    invalid['layers'][0]['polygons_dbu'][0][1][1] += 1
    run(invalid)
    invalid = copy.deepcopy(cases['shared_after.json'])
    invalid['layers'][1]['polygons_dbu'][0][2][1] += 1
    run(invalid)
print('30 geometry checks passed')
