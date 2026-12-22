"""Compare native fields against the established CLI on an asymmetric grid."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'fixtures'))
import generate

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    manifest = generate.board(root / 'source', 'ring')
    manifest['grid_m']['x'] = [0, 1e-6, 3e-6, 6e-6]
    path = root / 'source' / 'manifest.json'
    path.write_text(json.dumps(manifest))
    for binary, name in zip(sys.argv[1:], ('i25', 'native')):
        subprocess.run([binary, '--manifest', str(path), '--output', str(root/name)], check=True)
    reports = [json.loads((root/n/'evidence.json').read_text()) for n in ('i25', 'native')]
    # Array names and byte layout are part of the existing evidence contract.
    old, native = [r['arrays'] for r in reports]
    assert 'thermal mapped_problem consumed native Mapping' in reports[1]['material_evidence']['risks']
    ny, nx, nz = old['fraction']['shape']
    assert nx != ny, 'fixture must expose an axis-order error'
    for key in ('material', 'fraction', 'vertical_fraction', 'through', 'direction', 'unconfirmed'):
        assert native[key]['shape'] == [nx, ny, nz]
        code = {'<u4': 'I', '<f8': 'd', '|u1': 'B'}[old[key]['dtype']]
        def read(name, ref):
            data = (root/name/ref['path']).read_bytes()
            return struct.unpack('<'+code*(nx*ny*nz), data)
        a, b = read('i25', old[key]), read('native', native[key])
        for i in range(nx):
            for j in range(ny):
                for k in range(nz):
                    assert b[(i*ny+j)*nz+k] == a[(j*nx+i)*nz+k]
