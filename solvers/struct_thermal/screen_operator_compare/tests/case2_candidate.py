"""Synthetic candidate contract vectors; no RB1 input.

Adapter rc: 0 accepted, 2 validated rejection, 3 unimplemented (always red).
These field spellings are candidate-only, not a frozen public schema.
"""
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'fixtures'))
from generate import CASE, compact, projected_case, zero_power_case


def fixture():
    z = [-0.001]
    for i in range(22):
        z.append(z[-1] + (i + 1) * 2.3e-6)
    return dict(schema='chipcae.screen-case/2', units='SI',
                footprint_m=[-0.028, -0.022, 0.028, 0.022], z_m=z,
                materials=[dict(id='A', k_W_mK=13.7), dict(id='B', k_W_mK=4.2)],
                layers=[dict(id=f'L{i}', zmin_m=z[i], zmax_m=z[i+1],
                             material_id='A' if i % 2 else 'B') for i in range(22)],
                boundaries={face: dict(kind='adiabatic') for face in
                            ('xmin', 'xmax', 'ymin', 'ymax', 'zmin', 'zmax')},
                surface_sources=[dict(id='synthetic-die', rect_m=[-0.01, -0.009, 0.012, 0.008],
                                      z_m=z[11], power_W=0.137)])


def vectors():
    base = fixture()
    base['boundaries']['zmax'] = dict(kind='convection', ambient_K=299.3, h_W_m2K=71.2)
    yield 'signed_si_22', compact(base), 0
    yield 'v1_not_promoted', compact(CASE), 2
    for face in base['boundaries']:
        for kind in ('adiabatic', 'temperature', 'convection'):
            c = deepcopy(base)
            c['boundaries'][face] = dict(kind=kind)
            if kind == 'temperature':
                c['boundaries'][face]['temperature_K'] = 301.7
            if kind == 'convection':
                c['boundaries'][face].update(ambient_K=298.9, h_W_m2K=19.1)
            yield f'bc_{face}_{kind}', compact(c), 0
    changes = {
        'units_missing': lambda c: c.pop('units'),
        'nonfinite': lambda c: c['z_m'].__setitem__(5, float('inf')),
        'nonmonotone_z': lambda c: c['z_m'].__setitem__(slice(4, 6), c['z_m'][4:6][::-1]),
        'zero_thickness': lambda c: c['layers'][0].update(zmax_m=c['z_m'][0]),
        'negative_thickness': lambda c: c['layers'][1].update(zmax_m=c['z_m'][0]),
        'overlap': lambda c: c['layers'][1].update(zmin_m=c['z_m'][0]),
        'out_of_bounds': lambda c: c['surface_sources'][0].update(rect_m=[-0.04, 0, 0.01, 0.01]),
        'unknown_field': lambda c: c.update(unknown=1),
        'missing_face': lambda c: c['boundaries'].pop('xmin'),
        'interface_off_axis': lambda c: (c['layers'][0].update(zmax_m=c['z_m'][1]+1e-8), c['layers'][1].update(zmin_m=c['z_m'][1]+1e-8)),
    }
    for name, change in changes.items():
        c = deepcopy(base)
        change(c)
        yield name, json.dumps(c, separators=(',', ':')), 2
    yield 'duplicate_key', compact(base).replace('"units":"SI"', '"units":"SI","units":"SI"'), 2
    # Existing C:20 raw JSON safety gate; not a physical model or handoff budget.
    yield 'original_json_gate', compact(base) + ' ' * (1024 * 1024), 2


def main():
    exe, name = sys.argv[1:3]
    if name == 'v1_regression':
        cases = [(compact(CASE), 0), (compact(projected_case()), 0),
                 (compact(zero_power_case()), 0), (compact(fixture()), 2)]
        for dimension in (0, 1):
            c = deepcopy(CASE)
            c['footprint_um'][dimension] = 1601
            cases.append((compact(c), 2))
        for raw, expected in cases:
            p = subprocess.run([exe, 'v1'], input=raw, text=True, capture_output=True)
            assert p.returncode == expected, (p.returncode, p.stderr)
            if expected == 0:
                assert p.stdout == 'chipcae.screen-case/1\ncc_struct_tpfa/1\n', p.stdout
        return
    raw, expected = {n: (raw, rc) for n, raw, rc in vectors()}[name]
    p = subprocess.run([exe, 'v2'], input=raw, text=True, capture_output=True)
    print(f'{name}: parser_raw_rc={p.returncode}; expected={expected}; {p.stderr.strip()}', flush=True)
    assert p.returncode == expected, 'unimplemented is not validated acceptance/rejection'
    reasons = dict(v1_not_promoted='SCHEMA', units_missing='UNITS_MISSING',
                   nonfinite='NONFINITE', nonmonotone_z='Z_NONMONOTONE',
                   zero_thickness='THICKNESS_NONPOSITIVE', negative_thickness='THICKNESS_NONPOSITIVE',
                   overlap='OVERLAP', out_of_bounds='OUT_OF_BOUNDS',
                   unknown_field='UNKNOWN_FIELD', missing_face='FACE_MISSING',
                   interface_off_axis='INTERFACE_OFF_AXIS', duplicate_key='DUPLICATE_KEY',
                   original_json_gate='RAW_JSON_GATE')
    if expected == 2:
        assert reasons[name] in p.stderr.split(), (reasons[name], p.stderr)
    else:
        actual = json.loads(p.stdout)
        wanted = json.loads(raw)
        assert actual == wanted, (actual, wanted)
        assert len(actual['z_m']) == 23 and len(actual['layers']) == 22
        assert actual['footprint_m'] == [-0.028, -0.022, 0.028, 0.022]
        assert actual['footprint_m'][2] - actual['footprint_m'][0] == 0.056
        assert actual['footprint_m'][3] - actual['footprint_m'][1] == 0.044



if __name__ == '__main__':
    main()
