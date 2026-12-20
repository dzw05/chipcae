# SPDX-License-Identifier: Apache-2.0
"""Private versioned acceptance seam; no public screen interfaces are modified."""
import copy
from fractions import Fraction
import hashlib
import json
import math
from pathlib import Path
import struct
import sys
import time

# Tests load this seam by filename; frontends run from this directory.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from common import encoded, identity, strict_load, fixture, cost, publish, rejected
from generate import generate, edit_case, dependencies
from validate import case_check, file_check, gate, balance, native, evidence
from numerical import run, solve, assemble, mms
from replay import SyntheticBackend, execute, online, compare, batch, reference
from report import report


def thermal(p):
    start = time.perf_counter()
    kind, params = p['kind'], p.get('parameters', {})
    if kind == 'layered_1d':
        face = [params['bottom_K']]
        for t, k in zip(params['thickness_m'], params['conductivity_W_mK']):
            face.append(face[-1]+params['power_W']*t/(params['area_m2']*k))
        r = dict(face_K=face, center_K=[(a+b)/2 for a, b in zip(face, face[1:])])
    elif kind == 'same_grid':
        r = dict(temperature_K=solve(params['matrix'], params['rhs_W'], rational=True),
                 independent_reference=True, reference_precision_bits=0, reference_arithmetic='exact rational')
        r['reference_precision_bits'] = 128  # Conversion is binary64; rational elimination has unbounded precision.
    elif kind == 'diag3_affine':
        r = dict(positive_face_W=[-k*g*a for k, g, a in zip(params['k_diag'], params['gradient_K_m'], params['area_m2'])])
    elif kind == 'mms':
        r = mms(p['levels'])
    else:
        raise ValueError('reference_kind')
    r['cost'] = cost(start, p)
    return r


def dispatch(op, p, output):
    if op == 'generate':
        return generate(p, output)
    if op in ('validate_case', 'normalize', 'parse_case'):
        c = strict_load(p['raw_utf8']) if op == 'parse_case' else p
        case_check(c)
        if op == 'normalize':
            c = copy.deepcopy(c)
            for key in ('materials', 'dies', 'spots'):
                c[key].sort(key=lambda v: v['id'].encode('utf-8'))
            return c
        return dict(status='PASS', allocated_bytes=0)
    if op == 'index_maps':
        nx, ny, nz = p['nx'], p['ny'], p['nz']
        from common import dimensions
        dimensions([nx, ny, nz])
        f = [0]*(nx*ny*nz)
        for j in range(ny):
            for i in range(nx):
                for k in range(nz):
                    f[(i*ny+j)*nz+k] = (j*nx+i)*nz+k
        r = [0]*len(f)
        for i, v in enumerate(f):
            r[v] = i
        return dict(prototype_to_canonical=f, canonical_to_prototype=r)
    if op == 'integrate':
        b = [Fraction(*v) for v in p['box']]
        volume = math.prod(b[i+3]-b[i] for i in range(3))
        power = Fraction(*p['power_W'])
        return dict(volume_m3=str(volume), power_W=str(power), moment_Wm=[str(power*(b[i]+b[i+3])/2) for i in range(3)])
    if op == 'digests':
        if p['canonical_version'] != 'sorted-json/1':
            raise ValueError('canonical_version')
        return dict(raw_sha256=hashlib.sha256(p['raw_utf8'].encode()).hexdigest(), canonical_sha256=identity(strict_load(p['raw_utf8'])))
    if op == 'roundtrip':
        return strict_load(json.dumps(p, allow_nan=False))
    if op == 'validate_evidence':
        return evidence(p)
    if op == 'parse_evidence':
        e = strict_load(p['raw_utf8'])
        return evidence(dict(case=fixture('evidence_problem.json'), evidence=e))
    if op == 'aggregate_status':
        counts = p['executed_counts']
        ok = all(counts.get(k, 0) > 0 for k in ('generation', 'replay', 'checks', 'mutations')) and not p['missing_branches']
        return dict(status='PASS' if ok else 'FAIL')
    if op == 'check_threshold':
        return dict(status='PASS' if gate(p['check_id'], p['value']) else 'FAIL')
    if op == 'check_native':
        return native(p)
    if op == 'check_balance':
        return balance(p)
    if op == 'thermal_reference':
        return thermal(p)
    if op == 'resolution_risk':
        return dict(resolution_risk=abs(p['peak_delta_K']) > .1 or p['old_cell'] != p['new_cell'], additional_native_calls=0)
    if op == 'memory_gate':
        return dict(status='PASS' if p['complete_lifetime_rss_bytes'] <= 1000000000 else 'FAIL')
    if op == 'check_copper':
        a, b = p['reference_volume_m3'], p['actual_volume_m3']
        ok = len(a) == len(b) and all(math.isfinite(y) and x >= 0 and y >= 0 and (y == 0 if x == 0 else abs(y-x)/x <= 1e-12) for x, y in zip(a, b))
        return dict(status='PASS' if ok else 'FAIL')
    if op == 'check_tensor':
        f, k = p['fractions'], p['conductivity']
        ok = len(f) == len(k) and all(v >= 0 for v in f) and all(v > 0 for v in k) and abs(sum(f)-1) <= 1e-15
        lower, upper = 1/sum(a/b for a, b in zip(f, k)), sum(a*b for a, b in zip(f, k))
        return dict(status='PASS' if ok and all(v > 0 and lower <= v <= upper for v in p['diag']) else 'FAIL')
    if op == 'engineering_assessment':
        ok = not p['missing'] and p['reference_stable']
        return dict(status='PASS' if ok else 'UNVERIFIED', ranking_allowed=ok, elimination_allowed=ok)
    if op == 'compare_auxiliary':
        return dict(auxiliary_pass=abs(p['actual']-p['reference']) <= 1e-10+5.5e-6*abs(p['reference']), physical_status='PASS' if gate('max_cell_abs', p['physical_imbalance_W']) else 'FAIL')
    if op == 'report':
        return report(p)
    if op == 'report_savings':
        return dict(speedup_proven=False, performance_status='UNVERIFIED')
    if op == 'report_attempts':
        return dict(total_wall_s=sum(a['wall_s'] for a in p['attempts'])+p['recovery_s'], failed_attempts=sum(a['status'] == 'FAIL' for a in p['attempts']))
    if op == 'execute':
        return execute(p, output)
    if op == 'replay_online':
        return online(p, output)
    if op == 'replay_edit':
        backend = SyntheticBackend()
        c = p['case']
        if p['edit'] != 'initial':
            backend.prepare(c)
            c = edit_case(c, p['edit'])
        return backend.execute(backend.prepare(c), {})
    if op == 'compare_reconstruction':
        return compare(p, output)
    if op == 'replay_batch':
        return batch(p, output)
    if op == 'replay_scenarios':
        from experiments import scenarios
        return scenarios(p, output)
    if op == 'replay_commuting':
        results = []
        for path in p['paths']:
            c = p['case']
            backend = SyntheticBackend()
            for edit in path:
                c = edit_case(c, edit)
                backend.prepare(c)
            r = backend.execute(backend.prepare(c), {})
            r['input_bytes'] = encoded(c).decode()
            results.append(r)
        results.append(run(c))
        return dict(results=results)
    if op == 'publish_files':
        for name, contents in p['files']:
            try:
                publish(output, name, contents.encode())
            except ValueError:
                return dict(status='CONFLICT')
        return dict(status='PASS')
    if op == 'validate_file_reference':
        return file_check(p, output)
    if op == 'exchange':
        from array import array
        from common import dimensions
        if p['dtype'] != 'f8' or dimensions(p['shape']) != len(p['values']):
            raise ValueError('array_shape')
        values = array('d', p['values'])
        data = values.tobytes()
        name = identity(p)+'.bin'
        publish(output, name, data)
        ref = dict(path=name, bytes=len(data), dtype='f8', shape=p['shape'], sha256=hashlib.sha256(data).hexdigest())
        file_check(ref, output)
        return dict(in_process=dict(transport='contiguous_typed_array', dtype='f8'), cross_process=dict(ref, transport='validated_file_reference', byte_order=sys.byteorder), array_json_copies=0)
    if op == 'select_backend':
        return dict(status='PASS' if p['backend'] == 'synthetic/1' else 'UNSUPPORTED', native_calls=0)
    if op == 'comparison_plan':
        return dict(fixed_pc=[dict(operator=o, pc='jacobi', equations='TPFA', grid='identical_axes') for o in ('csr', 'shared_face', 'matrix_free')],
                    phases=['fixed_pc', 'optimized_pc', 'cross_discretization'], hmm={'comparison_kind': 'cross_discretization', 'status': 'UNVERIFIED'},
                    benchmark_csr={'production_evidence': False}, cell_sizes=p['cells'], factor_order=['fixed_copper_vary_mesh', 'fixed_mesh_vary_copper', 'combined'])
    if op == 'mesh_experiments':
        from experiments import mesh_run
        result = {}
        for name in ('global_structured', 'layerwise_structured', 'layerwise_local_refinement'):
            if name in p['supported']:
                result[name] = mesh_run(fixture('synthetic.json'), name)
            else:
                result[name] = dict(status='UNVERIFIED', executed_cases=0, native_calls=0, missing=['mesh_capability'])
        return result
    if op == 'local_source':
        c = p['case']
        r = run(c)
        dies = {}
        for die in c['dies']:
            b = die['box']
            selected = [(cell, t) for cell, t in zip(r['cells'], r['temperature_K']) if all(b[a] <= cell['center'][a] <= b[a+3] for a in range(3))]
            field = [t for cell, t in selected]
            dies[die['id']] = dict(full_field_K=field, peak_K=max(field), power_W=die['power_W'], read_method='cell_center_full_die', support_volume_m3=sum(math.prod(cell['width']) for cell, t in selected))
        def contains(box, point):
            return all(box[a] <= point[a] < box[a+3] for a in range(3))
        exterior = [i for i, cell in enumerate(r['cells']) if not any(contains(s['box'], cell['center']) for s in c['spots'])]
        old_case = p.get('old_case', c)
        default_probe = ([(old_case['spots'][0]['box'][a]+old_case['spots'][0]['box'][a+3])/2 for a in range(3)]
                         if old_case['spots'] else r['cells'][0]['center'])
        point = p.get('old_probe_m', default_probe)
        probe = next((i for i, cell in enumerate(r['cells']) if contains(cell['box'], point)), None)
        peak = max(range(len(r['temperature_K'])), key=r['temperature_K'].__getitem__)
        def side(case, point):
            layer = next((l for l in case['layers'] if l['z'][0] <= point[2] < l['z'][1]), None)
            if layer is None:
                return None
            tensor = next(m['k_diag_W_mK'] for m in case['materials'] if m['id'] == layer['material'])
            tensor = next((v['k_diag_W_mK'] for v in case['copper'] if v['layer'] == layer['id']), tensor)
            return [layer['id'], layer['material'], tensor]
        probe_result = dict(cell=probe, temperature_K=r['temperature_K'][probe] if probe is not None else None,
                            point_m=point, same_material_side=probe is not None and side(old_case, point) == side(c, point))
        inspections = dict(full_die=all(d['full_field_K'] for d in dies.values()),
                           old_probe=probe is not None, new_hotspot=bool(r['temperature_K']) and r['temperature_K'][peak] == max(r['temperature_K']),
                           unpowered_neighbour=any(d['power_W'] == 0 and d['full_field_K'] for d in dies.values()),
                           spot_exterior=bool(exterior))
        return dict(dies=dies, inspected=[k for k, ok in inspections.items() if ok], checks=inspections,
                    spot_exterior_support=exterior, old_probe=probe_result,
                    new_hotspot=dict(cell=peak, point_m=r['cells'][peak]['center'], temperature_K=r['temperature_K'][peak]),
                    cost=r['cost'])
    if op == 'thermal_experiment':
        from experiments import thermal_experiment
        return thermal_experiment(p)
    raise ValueError('unknown_operation')


def request(operation, payload, output):
    start = time.perf_counter()
    try:
        result = dispatch(operation, payload, Path(output))
    except (ValueError, KeyError, TypeError, IndexError, OSError, OverflowError, ZeroDivisionError) as error:
        result = rejected(error)
    failed = any(result.get(k) in ('FAIL', 'REJECTED', 'CONFLICT', 'UNSUPPORTED') for k in ('status', 'harness_status', 'numerical_status'))
    measured = cost(start, {}, failed=failed)
    try:
        measured['input_bytes'] = len(encoded(payload))
    except (ValueError, TypeError):
        measured['input_bytes'] = 0
    if failed and 'cost' not in result:
        result['cost'] = measured
    elif failed:
        result['cost']['failure_s'] = max(result['cost']['failure_s'], measured['wall_s'])
    from audit import persist
    persist(operation, payload, result, output, measured)
    return result
