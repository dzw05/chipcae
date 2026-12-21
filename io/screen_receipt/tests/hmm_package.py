"""A one-cell manufactured face system. Four insulated faces, fixed bottom,
Robin top. Local rows couple the five free faces to the fixed face only."""
import copy
import decimal
import hashlib
import platform
import struct
import json
from pathlib import Path
import subprocess
import sys
import tempfile

driver, fixtures, output = sys.argv[1:]
fixtures = Path(fixtures)


def call(operation, **fields):
    p = subprocess.run([driver], input=json.dumps(dict(operation=operation, **fields)),
                       text=True, capture_output=True, check=True)
    return json.loads(p.stdout)


def independent_hash(kind, value):
    # Only the ASCII keys and finite binary64 values of this manufactured case.
    def encode(item):
        if isinstance(item, dict):
            return '{'+','.join(encode(k)+':'+encode(item[k]) for k in sorted(item))+'}'
        if isinstance(item, list):
            return '['+','.join(map(encode, item))+']'
        if isinstance(item, float):
            if item == 0:
                return '0'
            if 1e-6 <= abs(item) < 1e21:
                text = format(decimal.Decimal(repr(item)), 'f')
                return text.removesuffix('.0')
            return repr(item).replace('e-0', 'e-')
        return json.dumps(item, ensure_ascii=False, allow_nan=False)
    return hashlib.sha256(encode([kind, 'screen-c14n/1', value]).encode()).hexdigest()


def check_package(root, receipt):
    # Reconstruct logical dataset descriptors exclusively from the supplied arrays.
    arrays = {}
    for row in rows:
        if row['dtype'] == 'hex':
            continue
        fmt = {'i8': 'q', 'f8': 'd', 'u1': 'B'}[row['dtype']]
        raw = struct.pack('<'+str(len(row['data']))+fmt, *row['data'])
        arrays[row['path']] = dict(path=row['path'], shape=row['shape'], dtype=row['dtype'],
                                   sha256=hashlib.sha256(raw).hexdigest())
    native_paths = set('/'+p for p in (
        'cv/native_region_id', 'cv/centroid_m', 'cv/volume_m3', 'cv/part_off', 'cv/part',
        'cv/face_off', 'cv/face', 'face/lo', 'face/hi', 'face/side', 'face/area_m2',
        'face/centroid_m', 'face/normal', 'eq/face', 'eq/dof'))
    native_paths.update(p for p in arrays if p.startswith(vtk) and not p.endswith('/T_cell_K'))
    op_paths = set('/'+p for p in (
        'eq/row_off', 'eq/col', 'eq/A_W_K', 'eq/boundary_diag_W_K', 'eq/boundary_rhs_W',
        'local/alpha_W_K', 'local/b_W_K', 'local/block_off', 'local/S_W_K', 'local/L',
        'local/load_W', 'local/restore'))
    operator = dict(method=sel['method'], order='native CSR and local face order',
                    arrays=[arrays[p] for p in sorted(op_paths)])
    model_file = json.loads((Path(root)/'artifacts/model.json').read_text())
    settings = dict(sel['settings'], exact_paths=sorted(r['path'][6:] for r in rows
                                                       if r['dtype'] == 'hex'),
                    precision=53 if sys.platform == 'darwin' and platform.machine() == 'arm64'
                    else 113 if platform.machine() == 'aarch64' else 64,
                    rounding='nearest', accumulation='face order')
    native = dict(method=sel['method'], method_version='1', settings=settings,
                  regions=[dict(native_region_id=0, material_id='Si', material_side='A',
                                die_id='A', layer_id='layer')],
                  arrays=[arrays[p] for p in sorted(native_paths)])
    cmd = ctx['submit_without_case']
    definition = dict(method=sel['method'], method_version='1', settings=settings,
                      physics_hash=cmd['physics_hash'], capability_version=cmd['capability_version'],
                      checker_lock_sha256=cmd['checker_lock_sha256'], material_blocks=[],
                      material_evidence=None, boundary=case['boundary'], materials=case['materials'],
                      native_version=ctx['origin']['native_version'],
                      solver_version=ctx['origin']['solver_version'], read_method='cv-cell/1',
                      projection_version=sel['method'], recovery_version=sel['method'],
                      native_mesh_sig=independent_hash('native-mesh', native),
                      selection_mesh_sig=independent_hash('selection-mesh', sel),
                      operator_sig=independent_hash('operator', operator))
    if model_file['native'] != native or model_file['definition'] != definition:
        raise AssertionError('independent native or operator projection mismatch')
    if receipt['binding']['model_hash'] != independent_hash('model', definition):
        raise AssertionError('independent definition hash mismatch')
    if receipt['evidence']['field_sha256'] != arrays[vtk+'CellData/T_cell_K']['sha256']:
        raise AssertionError('independent temperature digest mismatch')
    payload = {k: v for k, v in receipt.items() if k != 'result_hash'}
    if receipt['result_hash'] != independent_hash('result', payload):
        raise AssertionError('independent result projection mismatch')


def digest(kind, value):
    return call('hash', kind=kind, payload=value)['sha256']


case = dict(schema='chipcae.screen-case/1', footprint_um=[1000000]*2,
            materials=[dict(material_id='Si', k_W_mK=1)],
            layers=[dict(layer_id='layer', thickness_um=1000000, material_id='Si')],
            dies=[dict(die_id='A', display_name='A', layer_id='layer', material_id='Si',
                       rect_um=[0, 0, 1000000, 1000000], power_W=1, spots=[])],
            boundary=dict(ambient_C=0, bottom_C=0, stress_free_C=0, top_W_m2K=1,
                          sides='adiabatic', contact='none'), metrics=['die_peak'])
ctx = json.loads((fixtures/'hash-vectors.json').read_text())
plan = ctx['preview_snapshot']
sel = plan['selection']
sel.update(method='fvm_hmm_face/1', axes_m={k: [0, 1] for k in 'xyz'},
           settings=dict(solver='manufactured', process=dict(ranks=1, threads=1)))
plan['planned_cells'] = 1
plan['context'].update(method=sel['method'], input_hash=digest('input', case),
                       physics_hash=digest('physics', case),
                       source_hash=call('hash', kind='source', raw_hex=json.dumps(case).encode().hex())['sha256'])
ctx['submit_without_case'].update(plan['context'], preview_sha256=digest('preview', plan))
sys.path.insert(0, str(fixtures))
from generate import originals
ctx['origin'] = originals(ctx, json.dumps(case), digest('command', ctx['submit_without_case']))
model = dict(selection=sel, material_blocks=[], material_evidence=None, temperature_kind='absolute_K',
             ambient_C=0., stress_free_C=0., datum_K=0., skipped_refinements=[],
             simplifications=['manufactured'], reuse=[])
rows = []


def add(path, values, dtype='f8', cols=1):
    shape = [len(values)] if cols == 1 else [len(values)//cols, cols]
    rows.append(dict(path=path, dtype=dtype, shape=shape, data=values))


vtk = '/VTKHDF/'
for key, values in dict(NumberOfPoints=[8], NumberOfCells=[1], NumberOfConnectivityIds=[8],
                        Connectivity=list(range(8)), Offsets=[0, 8]).items():
    add(vtk+key, values, 'i8')
add(vtk+'Points', [q for z in range(2) for x, y in ((0, 0), (1, 0), (1, 1), (0, 1))
                   for q in (x, y, z)], cols=3)
add(vtk+'Types', [12], 'u1')
for key in ['elem_gid', 'subcell', 'cv_id', 'native_region_id']:
    add(vtk+'CellData/'+key, [0], 'i8')
for prefix in [vtk+'CellData/', '/cv/']:
    add(prefix+'volume_m3', [1])
    add(prefix+'T_cell_K', [274.65])
for path, values in {
    'cv/native_region_id': [0], 'cv/part_off': [0, 1], 'cv/part': [0],
    'cv/face_off': [0, 6], 'cv/face': list(range(6)), 'source/off': [0, 1],
    'source/part': [0], 'face/lo': [0]*6, 'face/hi': [-1]*6, 'face/internal': [],
    'eq/row_off': list(range(6)), 'eq/col': list(range(5)), 'eq/face': [0, 1, 2, 3, 5],
    'eq/dof': [0, 1, 2, 3, -1, 4], 'local/block_off': [0, 36], 'balance/argmax_cv': [0]
}.items():
    add('/'+path, values, 'i8')
for key in ['cv/centroid_m', 'cv/moment_Wm', 'source/centroid_m',
            'source/geometry_moment_Wm', 'source/load_moment_Wm']:
    add('/'+key, [.5]*3, cols=3)
for key in ['cv/source_W', 'cv/q_vol_W_m3', 'source/power_W', 'source/volume_m3',
            'source/outside_m3', 'balance/input_W', 'balance/external_W', 'local/alpha_W_K']:
    add('/'+key, [1])
for key in ['cv/balance_W', 'balance/global_W', 'balance/max_cell_abs_W']:
    add('/'+key, [0])
flux = [0]*4+[.5, .5]
add('/face/side', list(range(1, 7)), 'u1')
add('/face/area_m2', [1]*6)
normal = [(1 if i % 2 else -1) if i//2 == j else 0 for i in range(6) for j in range(3)]
add('/face/normal', normal, cols=3)
add('/face/centroid_m', [.5+.5*n for n in normal], cols=3)
add('/face/T_face_K', [273.15]*5+[273.65])
add('/face/out_lo_W', flux)
add('/face/out_hi_W', [])
add('/balance/side_W', flux)
for key, values in [('cv/balance_W', [0]), ('balance/side_W', flux), ('balance/external_W', [1]),
                    ('balance/global_W', [0]), ('balance/max_cell_abs_W', [0])]:
    add('/exact/'+key, [float(v).hex() for v in values], 'hex')
add('/eq/reference_K', [273.15])
add('/eq/A_W_K', [1]*4+[2])
add('/eq/x_K', [0]*4+[.5])
add('/eq/rhs_W', [0]*4+[1])
add('/eq/lambda_K', [0]*5+[.5])
add('/eq/boundary_diag_W_K', [0]*5+[1])
add('/eq/boundary_rhs_W', [0]*6)
add('/local/b_W_K', [0]*5+[1])
add('/local/load_W', [0]*5+[1])
add('/local/L', [0]*20+[1, 0, 0, 0], cols=4)
add('/local/restore', [1, 0, 0, 0], cols=4)
add('/local/S_W_K', [(5 if i == 4 else 1) if i == j else -1 if 4 in (i, j) else 0
                      for i in range(6) for j in range(6)])
with tempfile.TemporaryDirectory(dir=output) as root:
    args = dict(path=root, case=case, context=ctx, model=model, geometry=dict(datasets=rows))
    result = call('write_receipt', **args)
    if not result.get('ok') or not result.get('publication_blocked'):
        raise AssertionError(result)
    got = call('read_receipt', path=root, expected_case=case, expected_context=ctx)
    if not got.get('ok') or got['receipt'] != result['receipt']:
        raise AssertionError(got)
    check_package(root, got['receipt'])
    checks = got['receipt']['checks']
    if checks['residual_relative'] != 0 or checks['side_W']['zmin'] != .5 or checks['global_W'] != 0:
        raise AssertionError(checks)
    failures = []
    for group, key, replacement in [
            ('binding', 'extra', 1), ('binding', 'native_calls', 2),
            ('binding', 'pid', 0), ('binding', 'start_sha256', 'invalid'),
            ('cost', 'self_step_rss_bytes', 10.5), ('model', 'reuse', [None])]:
        broken = copy.deepcopy(got['receipt'])
        broken[group][key] = replacement
        del broken['result_hash']
        broken['result_hash'] = digest('result', broken)
        (Path(root)/'receipt.json').write_text(json.dumps(broken))
        rejected = call('read_receipt', path=root, expected_case=case, expected_context=ctx)
        if rejected.get('ok') or not rejected.get('publication_blocked'):
            failures.append((group, key))
    if failures:
        raise AssertionError(f'resealed corruptions accepted: {failures}')
for path in ('/eq/A_W_K', '/local/load_W', '/face/out_lo_W', '/eq/lambda_K', '/cv/T_cell_K',
             '/face/area_m2', '/face/centroid_m'):
    with tempfile.TemporaryDirectory(dir=output) as root:
        bad = copy.deepcopy(rows)
        next(r for r in bad if r['path'] == path)['data'][0] += 1
        args.update(path=root, geometry=dict(datasets=bad))
        result = call('write_receipt', **args)
        if result.get('ok') or result['errors'][0]['code'] != 'INTEGRITY_FAILED' or list(Path(root).iterdir()):
            raise AssertionError((path, result))
print('HMM package and seven independent corruptions passed')
key = dict(source_result_id='R', die_id='A', xyz_um=[1, 2, 3], frame='design',
           material_side='A', read_method='cv-cell/1')
probe = call('probe_merge', probes=[dict(key=key, origins=['fixed'])],
             cells=[dict(cv_id=0, die_id='A', bounds_m=[[0, 1]]*3, xyz_m=[.5]*3,
                         T_cell_K=274.65, ambient_C=0)])
point = probe['probes'][0]['point']
if not point or point['xyz_um'] != [1, 2, 3] or point['rise_ambient_K'] != 1.5:
    raise AssertionError(probe)
print('Six resealed metadata corruptions and off-centre probe passed')
