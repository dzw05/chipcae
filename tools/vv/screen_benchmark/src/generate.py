# SPDX-License-Identifier: Apache-2.0
"""Deterministic synthetic inputs, never derived from backend output."""
import argparse
import copy
import json
from pathlib import Path
from common import encoded, fixture, identity, publish
from validate import case_check

OBJECTS = ['M', 'L', 'K', 'b', 'recovery']


def dependency_inputs(c):
    geometry = [c['axes_m'], c['layers'], [(d['id'], d['box']) for d in c['dies']],
                [(s['id'], s['box']) for s in c['spots']]]
    return dict(M=geometry, L=[geometry, c['dies'], c['spots']],
                K=[c['axes_m'], c['layers'], c['materials'], c['copper'], c['connections'], c['boundary']['top_h_W_m2K']],
                b=[c['axes_m'], c['boundary']], recovery=c)


def dependencies(old, new, force=False):
    before = dependency_inputs(old) if old is not None else {}
    after = dependency_inputs(new)
    retained = [k for k in OBJECTS if not force and k in before and identity(before[k]) == identity(after[k])]
    return dict(retained=retained, rebuilt=[k for k in OBJECTS if k not in retained])


def edit_case(case, edit, step=1):
    c = copy.deepcopy(case)
    if edit in ('power', 'joint'):
        c['dies'][0]['power_W'] += step
    if edit in ('source_move', 'joint'):
        # Move spot vertically inside its parent while retaining both old and new support.
        box = c['spots'][0]['box']
        box[2], box[5] = (3, 4) if box[2] == 2 else (2, 3)
    if edit in ('cooling', 'joint'):
        c['boundary']['top_h_W_m2K'] += step
    if edit in ('copper', 'joint'):
        c['copper'] = [{'layer': 'top', 'k_diag_W_mK': [4, 3, 2]}]
    if edit in ('axes', 'joint'):
        c['axes_m']['x'][1] = 0.75 if c['axes_m']['x'][1] == 1 else 1
    return c


def generate(p, output):
    seed = p['seed']
    base = fixture('synthetic.json')
    base['dies'][0]['power_W'] += seed % 17
    if p['suite'] == 'batch':
        count, group = p.get('count', 32), p.get('group', 'mixed')
        if count not in (32, 64) or group not in ('same_operator', 'changed_operator', 'mixed'):
            raise ValueError('batch_configuration')
        candidates = []
        for i in range(count):
            c = copy.deepcopy(base)
            c['dies'][0]['power_W'] += i
            c['boundary']['top_h_W_m2K'] += 0 if group == 'same_operator' else i if group == 'changed_operator' else i % 4
            candidates.append(dict(id=f'b{seed}-{i}', physical_input=c,
                                   operator_identity=identity(dependency_inputs(c)['K'])))
        result = dict(schema='screen-benchmark-manifest/1', seed=seed, suite='batch', candidates=candidates)
    else:
        edits = ['initial'] + ['power']*7 + ['source_move']*5 + ['cooling']*3 + ['joint']*4
        versions, old = [], None
        c = base
        for i, edit in enumerate(edits):
            if i:
                c = edit_case(c, edit, i)
            version = dict(id=f'v{seed}-{i:02}', parent=versions[-1]['id'] if versions else None,
                           edit=edit, physical_input=c, expected_dependencies=dependencies(old, c),
                           representation='diag3', mesh='global_structured', operator='shared_face',
                           pc='jacobi', budget={'native_solves': 1})
            versions.append(version)
            old = c
        a = edit_case(base, 'copper')
        b = edit_case(base, 'source_move')
        paths = [[dict(edit='copper', physical_input=a), dict(edit='source_move', physical_input=edit_case(a, 'source_move'))],
                 [dict(edit='source_move', physical_input=b), dict(edit='copper', physical_input=edit_case(b, 'copper'))]]
        zero = copy.deepcopy(base)
        for die in zero['dies']:
            die['power_W'] = 0
        for spot in zero['spots']:
            spot['power_W'] = 0
        shifted = edit_case(base, 'axes')
        old_axes, new_axes = copy.deepcopy(base), copy.deepcopy(shifted)
        for obj in (old_axes, new_axes):
            obj['shape'] = [len(obj['axes_m'][a])-1 for a in 'xyz']
        result = dict(schema='screen-benchmark-manifest/1', seed=seed, suite=p['suite'], versions=versions,
                      scenarios={'branch_from_middle': [dict(versions[10], id='branch', parent=versions[9]['id'])],
                                 'undo_redo': [versions[-2], versions[-1]], 'reopen': versions[-1]},
                      special_cases={'axes_same_cell_count': [old_axes, new_axes], 'convection': edit_case(base, 'cooling'),
                                     'copper': a, 'zero_power': zero, 'reactivation': base}, commuting_paths=paths)
    publish(output, 'manifest-' + str(seed) + '-' + p['suite'] + '.json', encoded(result))
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--seed', required=True, type=int)
    parser.add_argument('--suite', choices=['interactive', 'batch', 'thermal'], required=True)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    print(json.dumps(generate(vars(args), args.output)))


if __name__ == '__main__':
    main()
