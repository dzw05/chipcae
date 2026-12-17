"""Assembly ODB++ boards must match the standalone reader and reject C-tier input."""
import json
import math
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from assembly_test_support import SOURCE, BUILD, CACHE, require, check

require('JSONCONS')
require('ECAD')
if 'CHIPCAE_ASSEMBLY_ODBPP_AVAILABLE:BOOL=ON' not in CACHE:
    print('SKIP: ODB++ reader not declared')
    raise SystemExit(77)

from jsonschema import Draft202012Validator


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    fixture = SOURCE / 'tests/integration/ecad/data/odbpp/kicad4l'
    job = root / 'job'
    shutil.copytree(fixture, job)
    matrix = job / 'matrix/matrix'
    matrix.write_text(re.sub(
        r'LAYER\s*\{[^}]*\}', lambda m: m[0] if re.search(
            r'TYPE=(SIGNAL|DIELECTRIC)\s', m[0]) else '', matrix.read_text()))
    dimensions = {'f.cu': (10, 10), 'in1.cu': (20, 15),
                  'in2.cu': (30, 20), 'b.cu': (36, 25)}
    for path in (job / 'steps/pcb/layers').glob('*/features'):
        features = 'UNITS=MM\n'
        if path.parent.name.lower() in dimensions:
            width, height = dimensions[path.parent.name.lower()]
            features += f'$0 rect{width * 1000}x{height * 1000}\nP 30 -25 0 P 0 0\n'
        path.write_text(features)
    mapping = root / 'map.json'
    mapping.write_text('{"copper":"cu","Copper":"cu","COPPER":"cu",'
                       '"FR4":"fr4_eq","fr4":"fr4_eq","layer:DIELECTRIC_1":"fr4_eq"}')
    document = {'schema': 'chipcae.assembly/0.1',
                'board': {'path': 'job', 'format': 'odbpp', 'material_map': 'map.json'},
                'parts': []}
    assembly = root / 'assembly.json'
    assembly.write_text(json.dumps(document))
    single_dir, assembly_dir = root / 'single', root / 'assembly'
    single_dir.mkdir()
    assembly_dir.mkdir()
    importer = str(BUILD / 'kernel/chipcae-import')
    single_stack = single_dir / 'board.stack.json'
    assembly_stack = assembly_dir / 'board.stack.json'
    # A different cwd also checks that assembly inputs resolve beside its JSON.
    check(subprocess.run(
        [importer, str(job), '-o', str(single_stack), '--material-map', str(mapping),
         '--report', str(single_dir / 'defects.json')],
        cwd=root.parent, text=True, capture_output=True, timeout=15), 0)
    check(subprocess.run(
        [importer, '--assembly', str(assembly), '-o', str(assembly_stack),
         '--report', str(assembly_dir / 'defects.json')],
        cwd=root.parent, text=True, capture_output=True, timeout=15), 0)
    for output in (single_dir, assembly_dir):
        for name in ('board.stack.json', 'board.stack.polyset',
                     'defects.json', 'import_report.json'):
            assert (output / name).is_file(), output / name
    single = json.loads(single_stack.read_text())
    assembled = json.loads(assembly_stack.read_text())
    Draft202012Validator(json.loads(
        (SOURCE / 'schema/stack-0.2.schema.json').read_text())).validate(assembled)
    order = ['F.CU', 'DIELECTRIC_1', 'IN1.CU', 'DIELECTRIC_2',
             'IN2.CU', 'DIELECTRIC_3', 'B.CU']
    # Copper recovers 35 micrometres from .copper_weight; dielectric mm convert to m.
    # Patterned copper uses the adjacent FR4 base material.
    expected = [(0.000035, 'Patterned'), (0.00020, 'Homogenized'),
                (0.000035, 'Patterned'), (0.00106, 'Homogenized'),
                (0.000035, 'Patterned'), (0.00020, 'Homogenized'),
                (0.000035, 'Patterned')]
    for stack in (single, assembled):
        assert [layer['name'] for layer in stack['layers']] == order
        for layer, (thickness, kind) in zip(stack['layers'], expected):
            assert math.isclose(layer['thickness'], thickness,
                                rel_tol=5.5e-6, abs_tol=1e-10), layer
            assert layer['kind'] == kind, layer
            assert layer['material'] == 'fr4_eq', layer
            if kind == 'Patterned':
                assert layer['copper']['metal'] == 'cu', layer
    # Exact equality is intentional: both entry points use the same reader.
    # The assembly writer's additional body field is outside this comparison.
    for left, right in zip(single['layers'], assembled['layers']):
        for field in ('name', 'thickness', 'kind', 'material', 'n_elem_min', 'grading'):
            assert left[field] == right[field], (left['name'], field, left, right)
        for layer in (left, right):
            assert type(layer['grading']) in (int, float), layer
        assert ('copper' in left) == ('copper' in right), (left, right)
        assert ('copper' in left) == (left['name'] in ('F.CU', 'IN1.CU', 'IN2.CU', 'B.CU'))
        if 'copper' in left:
            assert left['copper']['metal'] == right['copper']['metal'], (left, right)
            assert (left['copper']['polygons']['layer'] ==
                    right['copper']['polygons']['layer']), (left, right)
    for field in ('outline', 'unit', 'symmetry'):
        assert single[field] == assembled[field], (field, single, assembled)
    single_polyset = single_dir / 'board.stack.polyset'
    assembly_polyset = assembly_dir / 'board.stack.polyset'
    assert single_polyset.read_bytes() == assembly_polyset.read_bytes()
    reports = [json.loads((output / 'import_report.json').read_text())
               for output in (single_dir, assembly_dir)]
    for report in reports:
        assert not any(defect['tier'] == 'C' for defect in report['defects']), report
    assert {d['defect_id'] for d in reports[0]['defects']} == {
        d['defect_id'] for d in reports[1]['defects']}, reports

    shutil.copytree(fixture, root / 'original-job')
    document['board']['path'] = 'original-job'
    assembly.write_text(json.dumps(document))
    rejected_dir = root / 'rejected'
    rejected_dir.mkdir()
    rejected_stack = rejected_dir / 'board.stack.json'
    check(subprocess.run(
        [importer, '--assembly', str(assembly), '-o', str(rejected_stack),
         '--report', str(rejected_dir / 'defects.json')],
        cwd=root.parent, text=True, capture_output=True, timeout=15), 7)
    assert not rejected_stack.exists()
    print('Rejected assembly polyset present:',
          (rejected_dir / 'board.stack.polyset').exists())
