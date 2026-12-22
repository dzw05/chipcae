# SPDX-License-Identifier: Apache-2.0
"""Small executed mesh and thermal studies with explicit physical inputs."""
import copy
import math
import time
from common import fixture, cost, identity, publish, encoded
from numerical import run
from independent import reconstruct_mesh
from replay import reference, online


def mesh_cells(case, mesh):
    cells = []
    for z0, z1 in zip(case['axes_m']['z'], case['axes_m']['z'][1:]):
        xs = case['axes_m']['x']
        ys = case['axes_m']['y']
        if mesh != 'global_structured' and z0 >= 2:
            xs = sorted(set(xs + [(xs[0]+xs[1])/2]))
        for x0, x1 in zip(xs, xs[1:]):
            for y0, y1 in zip(ys, ys[1:]):
                boxes = [[x0, y0, z0, x1, y1, z1]]
                if mesh == 'layerwise_local_refinement' and x0 == xs[0] and y0 == ys[0] and z0 >= 2:
                    mid = (y0+y1)/2
                    boxes = [[x0, y0, z0, x1, mid, z1], [x0, mid, z0, x1, y1, z1]]
                for box in boxes:
                    center = [(box[a]+box[a+3])/2 for a in range(3)]
                    layer = next(l for l in case['layers'] if l['z'][0] <= center[2] < l['z'][1])
                    k = next(m['k_diag_W_mK'] for m in case['materials'] if m['id'] == layer['material'])
                    k = next((m['k_diag_W_mK'] for m in case['copper'] if m['layer'] == layer['id']), k)
                    cells.append(dict(box=box, center=center, width=[box[a+3]-box[a] for a in range(3)], conductivity=k))
    return cells


def mesh_run(case, mesh):
    start = time.perf_counter()
    cells = mesh_cells(case, mesh)
    n = len(cells)
    matrix, rhs, source = [[0.]*n for _ in cells], [0.]*n, [0.]*n
    edges, boundaries = [], []
    for u, c in enumerate(cells):
        box, w, k = c['box'], c['width'], c['conductivity']
        for v in range(u):
            other = cells[v]
            for axis in range(3):
                if box[axis] != other['box'][axis+3] and box[axis+3] != other['box'][axis]:
                    continue
                area = math.prod(max(0., min(box[d+3], other['box'][d+3])-max(box[d], other['box'][d])) for d in range(3) if d != axis)
                if not area:
                    continue
                g = area/(w[axis]/(2*k[axis])+other['width'][axis]/(2*other['conductivity'][axis]))
                matrix[u][u] += g
                matrix[v][v] += g
                matrix[u][v] -= g
                matrix[v][u] -= g
                edges.append((u, v, g))
        for on, datum, h in ((box[2] == case['axes_m']['z'][0], case['boundary']['bottom_K'], None),
                             (box[5] == case['axes_m']['z'][-1], case['boundary']['ambient_K'], case['boundary']['top_h_W_m2K'])):
            if on and h != 0:
                g = w[0]*w[1]/(w[2]/(2*k[2])+(1/h if h is not None else 0))
                matrix[u][u] += g
                rhs[u] += g*datum
                boundaries.append((u, g, datum))
        for obj in case['dies']+case['spots']:
            b = obj['box']
            overlap = math.prod(max(0., min(box[d+3], b[d+3])-max(box[d], b[d])) for d in range(3))
            source[u] += obj['power_W']*overlap/math.prod(b[d+3]-b[d] for d in range(3))
        rhs[u] += source[u]
    setup = time.perf_counter()
    result = run(case, prepared=(matrix, rhs, cells, edges, boundaries, source))
    ref_start = time.perf_counter()
    ref = reconstruct_mesh(case, mesh)
    error = max(abs(a-b) for a, b in zip(ref['temperature_K'], result['temperature_K']))
    result.update(mesh=mesh, physical_input=case, cell_count=n, errors={'max_temperature_K': error},
                  reference_cost_s=time.perf_counter()-ref_start, independent_reference=True,
                  executed_cases=1, status='PASS' if error <= 1e-5 and result['numerical_status'] == 'PASS' else 'FAIL')
    result['cost']['wall_s'] = time.perf_counter()-start
    result['cost']['stages_s']['operator'] += setup-start
    if result['status'] == 'FAIL':
        result['cost']['failure_s'] = result['cost']['wall_s']
    return result


def thermal_experiment(p):
    kind = p['kind']
    c = fixture('synthetic.json')
    c['id'] = kind
    mesh = 'global_structured'
    if kind == 'layered_1d':
        c['axes_m'] = dict(x=[0, 1], y=[0, 1], z=[0, 1, 3])
        c['materials'] = [dict(id='a', k_diag_W_mK=[2]*3), dict(id='b', k_diag_W_mK=[4]*3)]
        c['layers'] = [dict(id='bottom', material='a', z=[0, 1]), dict(id='top', material='b', z=[1, 3])]
        c['dies'] = [dict(id='passive', layer='top', box=[0, 0, 1, 1, 1, 3], power_W=0)]
        c['spots'] = []
        c['boundary']['ambient_K'] = 302
    elif kind == 'interlayer_oblique_gradient':
        c['materials'][0]['k_diag_W_mK'] = [2, 3, 5]
        c['copper'] = [dict(layer='top', k_diag_W_mK=[7, 4, 2])]
        c['boundary']['ambient_K'] = 305
        c['axes_m']['x'] = [0, .6, 2]
    elif kind == 'local_source':
        c['spots'][0]['box'] = [.2, .2, 2.2, .6, .6, 2.8]
        c['spots'][0]['power_W'] = 9
    elif kind == 'local_refinement':
        mesh = 'layerwise_local_refinement'
        c['spots'][0]['power_W'] = 7
    else:
        raise ValueError('thermal_kind')
    r = mesh_run(c, mesh)
    if kind == 'layered_1d':
        # Unit area, total conduction resistance 1 and film resistance 1:
        # upward datum difference 2 K gives 1 W downward heat flow.
        r['errors']['analytic_center_K'] = max(abs(a-b) for a, b in zip(r['temperature_K'], [300.25, 300.75]))
    r.update(engineering_status='UNVERIFIED', cell_savings_prove_speedup=False, missing=[])
    return r


def scenarios(p, output):
    history = online(p, output)
    by_id = {r['id']: r for r in history['versions']}
    from common import strict_load
    manifest = strict_load((output / ('manifest-'+str(p['seed'])+'-interactive.json')).read_text())
    results = {}
    for name in p['scenarios']:
        items = manifest['scenarios'][name]
        if isinstance(items, dict):
            items = [items]
        versions = []
        for v in items:
            # Branch is a new identity rooted in the requested historical parent.
            original = next((r for r in history['versions'] if r['id'] == v['id']), None)
            if original is not None:
                frozen = strict_load((output / 'frozen' / (v['id']+'.json')).read_text())
                reopened_identity = identity(frozen)
                expected_identity = original['frozen_response_identity']
                original = reference(frozen, v['physical_input'])
                original['frozen_response_identity'] = reopened_identity
                original['original_response_identity'] = expected_identity
            if original is None:
                from replay import SyntheticBackend
                backend = SyntheticBackend()
                parent = next(x for x in manifest['versions'] if x['id'] == v['parent'])
                backend.prepare(parent['physical_input'], parent)
                original = backend.execute(backend.prepare(v['physical_input'], v), {})
                original.update(id=v['id'], first_response_frozen=True,
                                cumulative_native_calls=backend.calls)
                publish(output, 'frozen/' + v['id'] + '.json', encoded(original))
                original['frozen_response_identity'] = identity(original)
                reference(original, v['physical_input'])
            r = copy.deepcopy(original)
            r['additional_native_calls'] = 0 if v['id'] in by_id else 1
            r['cumulative_native_calls'] = original.get('cumulative_native_calls', original['native_calls'])
            versions.append(r)
        results[name] = dict(versions=versions, additional_native_calls=sum(r['additional_native_calls'] for r in versions))
    if 'reopen' in results:
        r = results['reopen']['versions'][0]
        results['reopen'].update(identity=r['frozen_response_identity'], original_identity=r['original_response_identity'])
    return dict(scenarios=results, history_native_calls=history['versions'][-1]['cumulative_native_calls'])
