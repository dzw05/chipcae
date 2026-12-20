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
from common import encoded, identity, publish, strict_load, fixture
from generate import generate, edit_case, dependencies, dependency_inputs, OBJECTS
from numerical import run, assemble, solve
from validate import case_check


class SyntheticBackend:
    def __init__(self):
        self.previous = None
        self.objects = {}
        self.calls = 0
        self.evidence = {}

    def capabilities(self):
        return dict(method='synthetic/1', representations=['scalar', 'diag3'],
                    meshes=['global_structured'], max_cells=256,
                    production_evidence=False)

    def prepare(self, case, selection=None):
        prepare_start = time.perf_counter()
        case_check(case)
        force = (selection or {}).get('mode') in ('cold', 'rebuild')
        changes = dependencies(self.previous, case, force)
        deps = dependency_inputs(case)
        matrix, rhs, cells, edges, boundaries, source = assemble(case)
        values = dict(M=cells, L=source, K=(matrix, edges),
                      b=(boundaries, [v-s for v, s in zip(rhs, source)]), recovery=copy.deepcopy(case))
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
        matrix, edges = self.objects['K']['value']
        boundaries, boundary_rhs = self.objects['b']['value']
        source = self.objects['L']['value']
        prepared = (matrix, [b+s for b, s in zip(boundary_rhs, source)],
                    self.objects['M']['value'], edges, boundaries, source)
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
    result.update(identity=key, status='PASS', additional_native_calls=1)
    publish(output, name, encoded(result))
    return result


def reference(result, case):
    start = time.perf_counter()
    matrix, rhs, *_ = assemble(case)
    expected = solve(matrix, rhs, rational=True)
    result.update(max_difference_from_rebuild_K=max(abs(a-b) for a, b in zip(expected, result['temperature_K'])),
                  reference_authorization='independent-synthetic-reference',
                  reference_cost_s=time.perf_counter()-start)
    return result


def online(p, output):
    manifest = generate(dict(seed=p['seed'], suite='interactive'), output)
    backend = SyntheticBackend()
    versions, events = [], []
    for v in manifest['versions']:
        events.append(['deliver', v['id']])
        r = backend.execute(backend.prepare(v['physical_input']), {})
        r.update(id=v['id'], first_response_frozen=True)
        publish(output, 'frozen/' + v['id'] + '.json', encoded(r))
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
    return dict(runs=runs)


def batch(p, output):
    manifest = generate(dict(seed=p.get('seed', 1218), suite='batch', count=p['count'], group=p['group']), output)
    candidates, groups = [], {}
    # One factorization per operator could optimize this synthetic path. Each RHS
    # currently gets a solve; no production throughput claim is made.
    for item in manifest['candidates']:
        c = item['physical_input']
        r = reference(run(c), c)
        r.update(operator_id=item['operator_identity'], dof_id=identity(c['axes_m']),
                 rhs_independently_checked=True,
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
    manifest = strict_load(args.manifest.read_text())
    backend = SyntheticBackend()
    results = []
    for version in manifest.get('versions', manifest.get('candidates', [])):
        c = version['physical_input']
        case_check(c)
        if args.mode == 'cold':
            child = subprocess.run([sys.executable, '-B', str(Path(__file__).resolve()), '--worker'], input=encoded(c), capture_output=True, check=True)
            r = strict_load(child.stdout)
        else:
            r = backend.execute(backend.prepare(c, dict(mode=args.mode)), {})
        publish(args.output, 'frozen/' + version['id'] + '.json', encoded(r))
        results.append(reference(r, c))
    publish(args.output, 'replay.json', encoded(dict(results=results, backend=args.backend, mode=args.mode)))


if __name__ == '__main__':
    main()
