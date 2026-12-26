"""Synthetic contract checks for the standalone file converter."""
import json
import pathlib
import subprocess
import sys
import tempfile

case = dict(schema="chipcae.screen-case/2", units="SI", footprint_m=[0, 0, .002, .002],
            z_m=[0, .001, .002], materials=[dict(id="M", k_W_mK=10)],
            layers=[dict(id="L", material_id="M", zmin_m=0, zmax_m=.002)],
            boundaries={f: dict(kind="adiabatic") for f in
                        ("xmin", "xmax", "ymin", "ymax", "zmin", "zmax")},
            surface_sources=[dict(id="S", rect_m=[0, 0, .002, .002], z_m=.001, power_W=.1)])
case['boundaries']['zmin'] = dict(kind="temperature", temperature_K=300)
with tempfile.TemporaryDirectory() as tmp:
    src, dst = pathlib.Path(tmp)/'case.json', pathlib.Path(tmp)/'input.native'
    src.write_text(json.dumps(case))
    result = subprocess.run([sys.argv[1], str(src), str(dst), '2', '2'], capture_output=True)
    assert result.returncode == 0, result.stderr
    tokens = dst.read_text().split()
    assert tokens[:4] == ['chipcae.native-input/2', '2', '2', '2']
    assert 'explicit6' in tokens and 'fixed' in tokens and 'zmax' in tokens
    assert tokens[-8:] == ['D0', '0', '0', '0', '2', '2', '1', '0']
    case['units'] = 'mm'
    src.write_text(json.dumps(case))
    result = subprocess.run([sys.argv[1], str(src), str(dst), '2', '2'], capture_output=True)
    assert result.returncode == 2
    assert b'explicit SI' in result.stderr

# Regenerate the real synthetic input; never store its JSON in the repository.
import hashlib
import math
import struct
from copy import deepcopy
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] /
                       'solvers/struct_thermal/screen_operator_compare/tests'))
from case2_candidate import fixture
real = fixture()
real['boundaries']['zmax'] = dict(kind='convection', ambient_K=299.3, h_W_m2K=71.2)
real['boundaries']['zmin'] = dict(kind='temperature', temperature_K=301.7)
raw = json.dumps(real, separators=(',', ':'))
assert hashlib.sha256(raw.encode()).hexdigest() == '2fd7218f263825f5d20025cbce4a158904c585a83094d281039fff55af08b3bc'

def near(a, b):
    for _ in range(3):
        if a == b:
            return True
        a = math.nextafter(a, b)
    return False

with tempfile.TemporaryDirectory() as tmp:
    src, dst = pathlib.Path(tmp)/'real.json', pathlib.Path(tmp)/'real.native'
    def run(c, nx=224, ny=176, rc=0):
        src.write_text(json.dumps(c, separators=(',', ':')))
        p = subprocess.run([sys.argv[1], str(src), str(dst), str(nx), str(ny)],
                           capture_output=True, text=True)
        assert p.returncode == rc, (p.returncode, p.stderr)
        if rc:
            assert 'ulp' in p.stderr or 'chain' in p.stderr, p.stderr
            print('rejected:', p.stderr.strip())
            return
        lines = dst.read_text().splitlines()
        return [list(map(float, line.split())) for line in lines[2:5]]
    axes = run(real)
    assert [len(a)-1 for a in axes] == [224, 176, 22]
    assert math.prod(len(a)-1 for a in axes) == 867328
    # 225*177*22=876150 is the old grid; corrected 224*176*22=867328.
    for a in axes[:2]:
        assert all(not near(x, y) for x, y in zip(a, a[1:]))
    assert [struct.pack('d', x) for x in axes[2]] == [struct.pack('d', x) for x in real['z_m']]
    for d, a in enumerate(axes):
        print('axis %d min spacing=%.17g' % (d, min(y-x for x,y in zip(a,a[1:]))))
    for d, n, segment, expected in [(0,224,72,1.7347234759768071e-18),
                                     (1,176,120,3.4694469519536142e-18)]:
        lo, hi = real['footprint_m'][d], real['footprint_m'][d+2]
        old = sorted(set([hi if i == n else lo+(hi-lo)*i/n for i in range(n+1)] +
                         [s['rect_m'][k] for s in real['surface_sources'] for k in (d,d+2)]))
        assert old[segment+1]-old[segment] == expected
        print('old axis %d segment %d=%.17g' % (d,segment,expected))
    c = deepcopy(real)
    c['surface_sources'][0]['rect_m'][0] = -.01 + 1e-7
    a = run(c)[0]
    assert -.01 + 1e-7 in a and any(abs(x+.01)<1e-17 for x in a)
    print('real x gap=%.17g; z layer=%.17g' % (1e-7,axes[2][1]-axes[2][0]))
    # A second physical edge, with disjoint y extent, cannot disappear.
    for steps in (1,2,3,4):
        c = deepcopy(real)
        x = -.01
        for _ in range(steps):
            x = math.nextafter(x, math.inf)
        c['surface_sources'].append(dict(id='other',rect_m=[x,.01,.013,.015],
                                         z_m=c['z_m'][11],power_W=.01))
        a = run(c, rc=2 if steps<=2 else 0)
        if a:
            assert x in a[0] and -.01 in a[0]
            print('distinct edges steps=%d gap=%.17g' % (steps,x+.01))
    # Four-step physical edges with the generated node midway: ambiguous match.
    c = deepcopy(real)
    node = -.028 + .056*72/224
    left = math.nextafter(math.nextafter(node,-math.inf),-math.inf)
    right = math.nextafter(math.nextafter(node,math.inf),math.inf)
    c['surface_sources'][0]['rect_m'][0] = left
    c['surface_sources'].append(dict(id='other',rect_m=[right,.01,.013,.015],
                                     z_m=c['z_m'][11],power_W=.01))
    run(c,rc=2)
    # Three-step physical edges form a chain around a generated node.
    c['surface_sources'][1]['rect_m'][0] = math.nextafter(right,-math.inf)
    run(c,rc=2)
