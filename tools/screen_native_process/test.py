"""Contract checks for the standalone screen-case/2 file converter.

All inputs here are synthetic. The engineering-scale input regenerated below
(876150 cells before the 1-2 ulp edge fix, 867328 after) is a synthetic
fixture, not real RB1 data and not a real operating case.

Usage: test.py CONVERTER CASE [PRE_SNAP_CONVERTER]
"""
import hashlib
import json
import math
import pathlib
import struct
import subprocess
import sys
import tempfile
from copy import deepcopy

SKIP = 77
conv, name = sys.argv[1], sys.argv[2]
old_conv = sys.argv[3] if len(sys.argv) > 3 else ''


def small_case():
    c = dict(schema="chipcae.screen-case/2", units="SI", footprint_m=[0, 0, .002, .002],
             z_m=[0, .001, .002], materials=[dict(id="M", k_W_mK=10)],
             layers=[dict(id="L", material_id="M", zmin_m=0, zmax_m=.002)],
             boundaries={f: dict(kind="adiabatic") for f in
                         ("xmin", "xmax", "ymin", "ymax", "zmin", "zmax")},
             surface_sources=[dict(id="S", rect_m=[0, 0, .002, .002], z_m=.001, power_W=.1)])
    c['boundaries']['zmin'] = dict(kind="temperature", temperature_K=300)
    return c


def engineering_scale_synthetic_case():
    # Synthetic engineering-scale fixture (not real RB1); never store its JSON in the repository.
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] /
                           'solvers/struct_thermal/screen_operator_compare/tests'))
    from case2_candidate import fixture
    c = fixture()
    c['boundaries']['zmax'] = dict(kind='convection', ambient_K=299.3, h_W_m2K=71.2)
    c['boundaries']['zmin'] = dict(kind='temperature', temperature_K=301.7)
    raw = json.dumps(c, separators=(',', ':'))
    assert hashlib.sha256(raw.encode()).hexdigest() == \
        '2fd7218f263825f5d20025cbce4a158904c585a83094d281039fff55af08b3bc'
    return c


def near(a, b):
    for _ in range(3):
        if a == b:
            return True
        a = math.nextafter(a, b)
    return False


def run(binary, c, nx, ny, rc=0, reason=None):
    with tempfile.TemporaryDirectory() as tmp:
        src, dst = pathlib.Path(tmp) / 'case.json', pathlib.Path(tmp) / 'case.native'
        src.write_text(json.dumps(c, separators=(',', ':')))
        p = subprocess.run([binary, str(src), str(dst), str(nx), str(ny)],
                           capture_output=True, text=True)
        assert p.returncode == rc, (p.returncode, p.stderr)
        if rc:
            assert reason is not None and reason in p.stderr, (reason, p.stderr)
            print('rejected rc=%d: %s' % (p.returncode, p.stderr.strip()))
            return None
        lines = dst.read_text().splitlines()
        return lines, [list(map(float, line.split())) for line in lines[2:5]]


def other_source(c, x):
    c['surface_sources'].append(dict(id='other', rect_m=[x, .01, .013, .015],
                                     z_m=c['z_m'][11], power_W=.01))


def case_small_contract():
    c = small_case()
    lines, _ = run(conv, c, 2, 2)
    tokens = '\n'.join(lines).split()
    assert tokens[:4] == ['chipcae.native-input/2', '2', '2', '2']
    assert 'explicit6' in tokens and 'fixed' in tokens and 'zmax' in tokens
    assert tokens[-8:] == ['D0', '0', '0', '0', '2', '2', '1', '0']
    c['units'] = 'mm'
    run(conv, c, 2, 2, rc=2, reason='explicit SI')


def case_synthetic_scale_snapped():
    syn = engineering_scale_synthetic_case()
    _, axes = run(conv, syn, 224, 176)
    assert [len(a) - 1 for a in axes] == [224, 176, 22]
    # 225*177*22=876150 was the pre-fix grid of this synthetic input; fixed grid is 867328.
    assert math.prod(len(a) - 1 for a in axes) == 867328
    for a in axes[:2]:
        assert all(not near(x, y) for x, y in zip(a, a[1:]))
    assert [struct.pack('d', x) for x in axes[2]] == [struct.pack('d', x) for x in syn['z_m']]
    for d, a in enumerate(axes):
        print('axis %d min spacing=%.17g' % (d, min(y - x for x, y in zip(a, a[1:]))))


def case_pre_snap_failure_counterexample():
    # Runs the pre-fix converter binary (commit 4b6ba0be) on the same synthetic input.
    if not old_conv:
        print('SKIP: SCREEN_PRE_SNAP_CONVERTER (binary built from 4b6ba0be) not configured')
        sys.exit(SKIP)
    syn = engineering_scale_synthetic_case()
    _, axes = run(old_conv, syn, 224, 176)
    assert [len(a) - 1 for a in axes] == [225, 177, 22]
    assert math.prod(len(a) - 1 for a in axes) == 876150
    for d, segment, expected in [(0, 72, 1.7347234759768071e-18),
                                 (1, 120, 3.4694469519536142e-18)]:
        a = axes[d]
        assert a[segment + 1] - a[segment] == expected
        print('pre-snap axis %d segment %d=%.17g' % (d, segment, expected))
    _, fixed = run(conv, syn, 224, 176)
    for d in (0, 1):
        assert min(y - x for x, y in zip(fixed[d], fixed[d][1:])) > 1e-9


def case_thin_layer_kept():
    syn = engineering_scale_synthetic_case()
    c = deepcopy(syn)
    c['surface_sources'][0]['rect_m'][0] = -.01 + 1e-7
    _, axes = run(conv, c, 224, 176)
    assert -.01 + 1e-7 in axes[0] and any(abs(x + .01) < 1e-17 for x in axes[0])
    assert axes[2][1] - axes[2][0] == syn['z_m'][1] - syn['z_m'][0]
    print('kept x gap=%.17g; z layer=%.17g' % (1e-7, axes[2][1] - axes[2][0]))


def case_distinct_interfaces():
    syn = engineering_scale_synthetic_case()
    for steps in (1, 2, 3, 4):
        c = deepcopy(syn)
        x = -.01
        for _ in range(steps):
            x = math.nextafter(x, math.inf)
        other_source(c, x)
        if steps <= 2:
            run(conv, c, 224, 176, rc=2, reason='distinct physical edges within 2 ulp')
        else:
            _, axes = run(conv, c, 224, 176)
            assert x in axes[0] and -.01 in axes[0]
            print('distinct edges steps=%d kept gap=%.17g' % (steps, x + .01))


def case_ambiguous_multiple_edges():
    syn = engineering_scale_synthetic_case()
    node = -.028 + .056 * 72 / 224
    left = math.nextafter(math.nextafter(node, -math.inf), -math.inf)
    for right_steps in (2, 1):  # edges 4 and 3 ulp apart, generated node within 2 ulp of both
        right = node
        for _ in range(right_steps):
            right = math.nextafter(right, math.inf)
        c = deepcopy(syn)
        c['surface_sources'][0]['rect_m'][0] = left
        other_source(c, right)
        run(conv, c, 224, 176, rc=2, reason='within 2 ulp of multiple physical edges')


def case_chain_rejected():
    # Two generated nodes, 1 ulp apart, both within 2 ulp of the same physical edge.
    lo = hi = 1.0
    for _ in range(32):
        hi = math.nextafter(hi, 2.0)
    c = small_case()
    c['footprint_m'] = [lo, 0, hi, .002]
    c['surface_sources'][0]['rect_m'] = [lo, 0, hi, .002]
    run(conv, c, 32, 2, rc=2, reason='chain of uniform nodes snapping to physical edge')


CASES = {k[5:]: v for k, v in globals().items() if k.startswith('case_')}
CASES[name]()
print('PASS', name)
