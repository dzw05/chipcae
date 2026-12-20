# SPDX-License-Identifier: Apache-2.0
"""Independent gates. No backend pass flag is trusted."""
import hashlib
import math
from pathlib import Path
from common import dimensions, finite, MISSING

LIMITS = {'original_relative': (3e-10, True), 'max_cell_abs': (1e-8, False),
          'global_abs': (1e-9, False), 'adiabatic_abs': (1e-9, False),
          'layered_error_K': (1e-6, True), 'same_grid_error_K': (1e-5, True),
          'diag3_face_relative': (1e-9, True), 'copper_relative': (1e-12, True)}


def gate(check, value):
    if not math.isfinite(value):
        return False
    if check == 'mms_order':
        return value >= 1.8
    threshold, inclusive = LIMITS[check]
    return abs(value) <= threshold if inclusive else abs(value) < threshold


def case_check(case):
    finite(case)
    required = {'schema', 'id', 'units', 'axes_m', 'materials', 'layers', 'dies',
                'spots', 'boundary', 'copper', 'connections'}
    if not required <= case.keys() or case.keys() - required - {'shape', 'refinements'}:
        raise ValueError('case_keys')
    if case['schema'] != 'screen-benchmark-case/1' or case['units'] != 'SI':
        raise ValueError('schema_or_unit')
    if not isinstance(case['id'], str) or not case['id']:
        raise ValueError('id')
    axes = case['axes_m']
    if set(axes) != {'x', 'y', 'z'}:
        raise ValueError('axes')
    for a in axes.values():
        if len(a) < 2 or any(x >= y for x, y in zip(a, a[1:])):
            raise ValueError('axis_order')
    shape = [len(axes[a])-1 for a in 'xyz']
    dimensions(case.get('shape', shape))
    if case.get('shape', shape) != shape:
        raise ValueError('shape_axes')
    ids = {}
    for collection in ('materials', 'layers', 'dies', 'spots', 'connections'):
        values = case[collection]
        if collection in ('materials', 'layers', 'dies') and not values:
            raise ValueError('empty_' + collection)
        keys = [v['id'] for v in values]
        if any(not isinstance(k, str) or not k for k in keys) or len(set(keys)) != len(keys):
            raise ValueError('duplicate_or_invalid_id')
        ids[collection] = set(keys)
    for material in case['materials']:
        if set(material) != {'id', 'k_diag_W_mK'} or len(material['k_diag_W_mK']) != 3 or min(material['k_diag_W_mK']) <= 0:
            raise ValueError('material')
    for layer in case['layers']:
        if set(layer) != {'id', 'material', 'z'} or layer['material'] not in ids['materials'] or layer['z'][0] >= layer['z'][1]:
            raise ValueError('layer')
    for die in case['dies']:
        if set(die) != {'id', 'layer', 'box', 'power_W'} or die['layer'] not in ids['layers'] or die['power_W'] < 0:
            raise ValueError('die')
    for obj in case['dies'] + case['spots']:
        box = obj['box']
        if len(box) != 6 or any(box[a] >= box[a+3] for a in range(3)):
            raise ValueError('volume')
        if any(box[a] < axes[d][0] or box[a+3] > axes[d][-1] for a, d in enumerate('xyz')):
            raise ValueError('box_bounds')
    for spot in case['spots']:
        if set(spot) != {'id', 'die', 'box', 'power_W'} or spot['die'] not in ids['dies'] or spot['power_W'] < 0:
            raise ValueError('spot')
        parent = next(d['box'] for d in case['dies'] if d['id'] == spot['die'])
        if any(spot['box'][a] < parent[a] or spot['box'][a+3] > parent[a+3] for a in range(3)):
            raise ValueError('spot_bounds')
    for connection in case['connections']:
        if set(connection) != {'id', 'start', 'end'} or connection['start'] not in ids['layers'] or connection['end'] not in ids['layers'] or connection['start'] == connection['end']:
            raise ValueError('via_connection')
    b = case['boundary']
    if set(b) != {'bottom_K', 'ambient_K', 'top_h_W_m2K', 'lateral'} or b['lateral'] != 'adiabatic' or b['top_h_W_m2K'] < 0:
        raise ValueError('boundary')
    # Copper is a benchmark-only list of per-layer diagonal conductivity overrides.
    if len({item['layer'] for item in case['copper']}) != len(case['copper']):
        raise ValueError('duplicate_copper_layer')
    for item in case['copper']:
        if set(item) != {'layer', 'k_diag_W_mK'} or item['layer'] not in ids['layers'] or len(item['k_diag_W_mK']) != 3 or min(item['k_diag_W_mK']) <= 0:
            raise ValueError('copper')
    return case


def file_check(ref, output):
    if set(ref) != {'path', 'bytes', 'dtype', 'shape', 'sha256'} or ref['dtype'] != 'f8':
        raise ValueError('file_schema')
    path = Path(ref['path'])
    if path.is_absolute() or '..' in path.parts:
        raise ValueError('file_path')
    current = Path(output)
    for part in path.parts:
        current /= part
        if current.is_symlink():
            raise ValueError('file_symlink')
    size = dimensions(ref['shape']) * 8
    if size != ref['bytes'] or current.stat().st_size != size:
        raise ValueError('file_length')
    if hashlib.sha256(current.read_bytes()).hexdigest() != ref['sha256']:
        raise ValueError('file_digest')
    return {'status': 'PASS', 'allocated_bytes': 0}


def balance(p):
    failed = []
    if any(not gate('max_cell_abs', v) for v in p['cell_W']):
        failed.append('cell')
    if not gate('global_abs', p['global_W']):
        failed.append('global')
    for side in ('xmin', 'xmax', 'ymin', 'ymax'):
        if side not in p['lateral_W'] or not gate('adiabatic_abs', p['lateral_W'][side]):
            failed.append(side)
    return dict(status='FAIL' if failed else 'PASS', failed_components=failed)


def native(p):
    finite(p)
    denom = math.sqrt(math.fsum(v*v for v in p['rhs']))
    if denom == 0:
        ok = p['native_exit'] == 'zero_rhs' and all(v == 0 for v in p['x'] + p['residual'])
        return dict(status='PASS' if ok else 'FAIL', branch='zero_rhs', relative_denominator=None)
    r = math.sqrt(math.fsum(v*v for v in p['residual']))/denom
    ok = p['native_exit'] == 'converged' and r <= min(p['rtol'], 3e-10)
    return dict(status='PASS' if ok else 'FAIL', branch='nonzero_rhs', relative_denominator=denom, original_relative=r)


def evidence(p):
    c, e = p['case'], p['evidence']
    finite(p)
    diagnostics = []
    if e.get('schema') != 'screen-benchmark-evidence/1':
        diagnostics.append('evidence_schema')
    for key, expected, diagnostic in (
        ('rhs_W', c['rhs_W'], 'rhs_mismatch'), ('operator', c['operator'], 'operator_mismatch'),
        ('indexing', c['indexing'], 'indexing_mismatch'), ('unit', c['unit'], 'unit_mismatch'),
        ('dies', c['dies'], 'missing_die'), ('binding', c['expected_binding'], 'binding_mismatch'),
        ('actual_reuse', c['expected_reuse'], 'reuse_mismatch'), ('method', c['method'], 'method_mismatch'),
        ('method_version', c['method_version'], 'method_mismatch')):
        if e.get(key) != expected:
            diagnostics.append(diagnostic)
    if e.get('native_calls') != 1:
        diagnostics.append('native_call_budget')
    x = e.get('temperature_K', [])
    n = len(c['rhs_W'])
    if len(x) != n:
        diagnostics.append('temperature_shape')
    else:
        residual = [sum(a*b for a, b in zip(row, x))-rhs for row, rhs in zip(c['operator'], c['rhs_W'])]
        if native(dict(rhs=c['rhs_W'], x=x, residual=residual, native_exit='converged', rtol=3e-10))['status'] != 'PASS':
            diagnostics.append('residual')
        # Independent network: diagonal remainder conducts to datum; off-diagonal is shared.
        expected = [[(-row[j])*(x[i]-x[j]) for j in range(i)] + [(sum(row))*x[i]] + [(-row[j])*(x[i]-x[j]) for j in range(i+1, n)] for i, row in enumerate(c['operator'])]
        if len(e.get('face_outward_W', [])) != n or any(len(a) != len(b) or any(abs(u-v) >= 1e-9 for u, v in zip(a, b)) for a, b in zip(e.get('face_outward_W', []), expected)):
            diagnostics.append('face_orientation')
    return dict(harness_status='FAIL' if diagnostics else 'PASS', diagnostics=diagnostics,
                engineering_status='UNVERIFIED', formal_product_acceptance=False,
                missing=sorted(set(e.get('missing', []) + MISSING)))


def main():
    import argparse
    import json
    from common import strict_load, rejected
    parser = argparse.ArgumentParser()
    parser.add_argument('--case', required=True, type=Path)
    args = parser.parse_args()
    try:
        case_check(strict_load(args.case.read_text()))
        result = dict(status='PASS', allocated_bytes=0)
    except (ValueError, KeyError, TypeError, OSError) as error:
        result = rejected(error)
    print(json.dumps(result))
    raise SystemExit(0 if result['status'] == 'PASS' else 1)


if __name__ == '__main__':
    main()
