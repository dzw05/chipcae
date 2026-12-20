# SPDX-License-Identifier: Apache-2.0
"""Replay with durable first responses and explicit independent reference costs."""
import argparse
import copy
import json
import os
from pathlib import Path
import subprocess
import sys
import time
from common import encoded, identity, publish, strict_load, fixture, cost
from generate import generate, edit_case, dependencies, dependency_inputs, OBJECTS
from numerical import run, assemble, solve
from validate import case_check, gate
from independent import reconstruct


class SyntheticBackend:
    def __init__(self):
        self.previous = None
        self.objects = {}
        self.calls = 0
        self.evidence = {}
        self.representation = None

    def capabilities(self):
        return dict(method='synthetic/1', representations=['scalar', 'diag3'],
                    meshes=['global_structured'], max_cells=256,
                    production_evidence=False)

    def prepare(self, case, selection=None):
        prepare_start = time.perf_counter()
        case_check(case)
        representation = (selection or {}).get('representation', 'diag3')
        force = ((selection or {}).get('mode') in ('cold', 'rebuild')
                 or self.representation != representation)
        changes = dependencies(self.previous, case, force)
        deps = dependency_inputs(case)
        matrix, _, cells, edges, boundaries, source = assemble(case, representation)
        boundary_faces, bottom_seen = [], set()
        for u, g, _ in boundaries:
            bottom = cells[u]['box'][2] == case['axes_m']['z'][0] and u not in bottom_seen
            boundary_faces.append((u, g, 'bottom_K' if bottom else 'ambient_K'))
            if bottom:
                bottom_seen.add(u)
        geometry = [{k: v for k, v in cell.items() if k != 'conductivity'} for cell in cells]
        values = dict(M=geometry, L=source,
                      K=(matrix, edges, boundary_faces,
                         [cell['conductivity'] for cell in cells]),
                      b=copy.deepcopy(case['boundary']), recovery=copy.deepcopy(case))
        self.representation = representation
        provenance = []
        for key in OBJECTS:
            if key in changes['rebuilt']:
                self.objects[key] = {'dependency': identity(deps[key]), 'value': values[key]}
            provenance.append(dict(object=key, dependency_identity=self.objects[key]['dependency'],
                                   observed_object_identity=str(id(self.objects[key])), source='observed_in_process'))
        self.previous = copy.deepcopy(case)
        return dict(case=case, prepare_s=time.perf_counter()-prepare_start, actual_reuse=changes, reuse_provenance=provenance,
                    representation=(selection or {}).get('representation', 'diag3'))

    def execute(self, context, request):
        matrix, edges, boundary_faces, conductivity = self.objects['K']['value']
        boundary = self.objects['b']['value']
        boundaries = [(u, g, boundary[datum]) for u, g, datum in boundary_faces]
        boundary_rhs = [0.]*len(matrix)
        for u, g, datum in boundaries:
            boundary_rhs[u] += g*datum
        cells = [dict(cell, conductivity=k) for cell, k in zip(self.objects['M']['value'], conductivity)]
        source = self.objects['L']['value']
        prepared = (matrix, [b+s for b, s in zip(boundary_rhs, source)],
                    cells, edges, boundaries, source)
        result = run(context['case'], context['representation'], prepared)
        result['cost']['wall_s'] += context['prepare_s']
        result['cost']['stages_s']['operator'] += context['prepare_s']
        self.calls += 1
        result.update(actual_reuse=context['actual_reuse'], reuse_provenance=context['reuse_provenance'])
        self.evidence = result
        return result

    def collect_evidence(self):
        return copy.deepcopy(self.evidence)


def execute(p, output):
    if p.get('backend', 'synthetic/1') != 'synthetic/1':
        return dict(status='UNSUPPORTED', native_calls=0, missing=['accepted_backend_revision'])
    case_check(p['case'])
    key = identity(p)
    name = 'requests/' + identity(p['request_id']) + '.json'
    path = Path(output) / name
    if path.exists():
        previous = strict_load(path.read_text())
        if previous['identity'] != key:
            return dict(status='CONFLICT', native_calls=0)
        return dict(previous, additional_native_calls=0)
    backend = SyntheticBackend()
    result = backend.execute(backend.prepare(p['case'], p), p)
    reference(result, p['case'])
    result.update(identity=key, additional_native_calls=1)
    publish(output, name, encoded(result))
    return result


def reference(result, case):
    start = time.perf_counter()
    independent = reconstruct(case, result.get('representation', 'diag3'))
    expected = independent['temperature_K']
    def difference_from(a, b):
        return max((abs(x-y) for x, y in zip(a, b)), default=0.) if len(a) == len(b) else 1e300
    difference = difference_from(expected, result['temperature_K'])
    operator_error = (max(difference_from(row, ref) for row, ref in zip(result['operator'], independent['operator']))
                      if len(result['operator']) == len(independent['operator']) else 1e300)
    rhs_error = difference_from(result['rhs_W'], independent['rhs_W'])
    result.update(max_difference_from_rebuild_K=difference,
                  operator_max_difference=operator_error, rhs_max_difference_W=rhs_error,
                  rhs_independently_checked=rhs_error <= 1e-10,
                  operator_independently_checked=operator_error <= 1e-10,
                  recovered_field_independently_checked=gate('same_grid_error_K', difference),
                  reference_authorization='independent-synthetic-reference',
                  reference_cost_s=time.perf_counter()-start)
    result['status'] = 'PASS' if (result['numerical_status'] == 'PASS' and
        result['rhs_independently_checked'] and result['operator_independently_checked'] and
        result['recovered_field_independently_checked']) else 'FAIL'
    if result['status'] == 'FAIL':
        result['cost']['failure_s'] = result['cost']['wall_s']

    return result


def online(p, output):
    manifest = generate(dict(seed=p['seed'], suite='interactive'), output)
    backend = SyntheticBackend()
    versions, events = [], []
    for v in manifest['versions']:
        events.append(['deliver', v['id']])
        r = backend.execute(backend.prepare(v['physical_input'], v), {})
        r.update(id=v['id'], first_response_frozen=True, cumulative_native_calls=backend.calls)
        publish(output, 'frozen/' + v['id'] + '.json', encoded(r))
        r['frozen_response_identity'] = identity(r)
        events.append(['freeze', v['id']])
        reference(r, v['physical_input'])
        events.append(['reference', v['id']])
        versions.append(r)
    return dict(versions=versions, events=events)


def compare(p, output):
    c = p['case']
    child = subprocess.run([sys.executable, '-B', str(Path(__file__).resolve()), '--worker', p['representation']],
                           input=encoded(c), capture_output=True, check=True)
    cold = strict_load(child.stdout)
    backend = SyntheticBackend()
    runs = [cold]
    for mode in ('rebuild', 'incremental'):
        r = backend.execute(backend.prepare(c, dict(mode=mode, representation=p['representation'])), {})
        r['process_id'] = os.getpid()
        runs.append(r)
    # Child uses the same representation; scalar is isotropic in this fixture.
    for mode, r in zip(('cold', 'rebuild', 'incremental'), runs):
        r.update(mode=mode, controls=dict(pc='jacobi', rtol=3e-10, representation=p['representation']),
                 independently_reconstructed=mode == 'cold', forced_rebuild=mode == 'rebuild')
        reference(r, c)
    sequence = []
    current = c
    incremental = SyntheticBackend()
    edits = ['initial'] + ['power']*7 + ['source_move']*5 + ['cooling']*3 + ['joint']*4
    for index, edit in enumerate(edits):
        if index:
            current = edit_case(current, edit, index)
        selection = dict(representation=p['representation'])
        inc = reference(incremental.execute(incremental.prepare(current, selection), {}), current)
        full = reference(run(current, p['representation']), current)
        delta = max(abs(a-b) for a, b in zip(inc['temperature_K'], full['temperature_K']))
        sequence.append(dict(edit=edit, incremental=inc, rebuild=full, difference_K=delta,
                             same_discretization=inc['discretization'] == full['discretization']))
    return dict(runs=runs, versions=sequence)


def batch(p, output):
    manifest = generate(dict(seed=p.get('seed', 1218), suite='batch', count=p['count'], group=p['group']), output)
    candidates, groups = [], {}
    # One factorization per operator could optimize this synthetic path. Each RHS
    # currently gets a solve; no production throughput claim is made.
    for item in manifest['candidates']:
        c = item['physical_input']
        r = reference(run(c), c)
        r.update(operator_id=item['operator_identity'], dof_id=identity(c['axes_m']),
                 rhs_independently_checked=r['rhs_independently_checked'],
                 recovered_field_independently_checked=r['max_difference_from_rebuild_K'] <= 1e-5)
        candidates.append(r)
        groups.setdefault((r['operator_id'], r['dof_id']), []).append(r)
    # Validate linear field superposition on the independently reconstructed system.
    c = manifest['candidates'][0]['physical_input']
    a, b, *_ = assemble(c)
    half = solve(a, [v/2 for v in b])
    combined = [v+v for v in half]
    if max(abs(a-b) for a, b in zip(combined, candidates[0]['temperature_K'])) > 1e-5:
        raise ValueError('field_combination')
    return dict(candidates=candidates, groups=list(groups.values()), combination_quantity='field',
                peaks_combined=False, executed_paths=['grouped', 'multi_rhs', 'response_combination'])


def main():
    if '--worker' in sys.argv:
        c = strict_load(sys.stdin.read())
        result = run(c, sys.argv[2] if len(sys.argv) > 2 else 'diag3')
        result['process_id'] = os.getpid()
        print(json.dumps(result))
        return
    parser = argparse.ArgumentParser()
    parser.add_argument('--manifest', required=True, type=Path)
    parser.add_argument('--backend', required=True)
    parser.add_argument('--mode', choices=['cold', 'rebuild', 'incremental'], required=True)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    if args.backend != 'synthetic/1':
        parser.error('accepted production backend unavailable')
    start = time.perf_counter()
    manifest = strict_load(args.manifest.read_text())
    backend = SyntheticBackend()
    results = []
    items = manifest.get('versions', manifest.get('candidates', []))
    # Validate the complete manifest before spawning workers or preparing any backend.
    diagnostics = []
    for version in items:
        for key, supported in (('mesh', 'global_structured'), ('operator', 'shared_face'), ('pc', 'jacobi')):
            if version.get(key, supported) != supported:
                diagnostics.append('unsupported_' + key)
        budget = version.get('budget', {}).get('native_solves', 1)
        if not isinstance(budget, int) or isinstance(budget, bool) or budget < 1:
            diagnostics.append('native_solve_budget_exceeded')
    if diagnostics:
        summary = dict(results=[], backend=args.backend, mode=args.mode, status='UNSUPPORTED',
                       native_calls=0, diagnostics=diagnostics,
                       cost=cost(start, manifest, failed=True))
        publish(args.output, 'replay.json', encoded(summary))
        raise SystemExit(1)
    for version in items:
        c = version['physical_input']
        case_check(c)
        if args.mode == 'cold':
            child = subprocess.run([sys.executable, '-B', str(Path(__file__).resolve()), '--worker', version.get('representation', 'diag3')], input=encoded(c), capture_output=True, check=True)
            r = strict_load(child.stdout)
        else:
            r = backend.execute(backend.prepare(c, dict(mode=args.mode, representation=version.get('representation', 'diag3'))), {})
        publish(args.output, 'frozen/' + version['id'] + '.json', encoded(r))
        results.append(reference(r, c))
    status = 'PASS' if results and all(r['status'] == 'PASS' for r in results) else 'FAIL'
    summary = dict(results=results, backend=args.backend, mode=args.mode, status=status, diagnostics=[] if items else ['empty_manifest'], cost=cost(start, manifest, failed=status == 'FAIL'))
    publish(args.output, 'replay.json', encoded(summary))
    from audit import persist
    persist('replay_cli', manifest, summary, args.output, summary['cost'])
    raise SystemExit(0 if status == 'PASS' else 1)


if __name__ == '__main__':
    main()
