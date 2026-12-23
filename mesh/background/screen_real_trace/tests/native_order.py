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

# Skipped artwork is registered only for exact silkscreen functions.
for function in ('SILKSCREEN', 'LEGEND', 'silkscreen', 'SOLDERPASTE', 'DOCUMENT',
                 'UNKNOWN', 'SILKSCREEN_EXTRA'):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        manifest = generate.board(root / 'source', 'ring')
        board = root / 'source' / 'board.xml'
        extra = (f'<Layer name="F.Silkscreen" layerFunction="{function}"/>'
                 '<Stackup><StackupGroup name="extra">'
                 '<StackupLayer layerOrGroupRef="F.Silkscreen" thickness="1"/>'
                 '</StackupGroup></Stackup>')
        board.write_text(board.read_text().replace('<Step name="board">',
                                                   extra + '<Step name="board">'))
        manifest['originals'] = [generate.file_ref(board)]
        path = root / 'source' / 'manifest.json'
        path.write_text(json.dumps(manifest))
        result = subprocess.run([sys.argv[2], '--manifest', str(path),
                                 '--output', str(root / 'out')], capture_output=True, text=True)
        if function in ('SILKSCREEN', 'LEGEND', 'silkscreen'):
            assert result.returncode == 0, result.stdout + result.stderr
            report = json.loads((root / 'out' / 'evidence.json').read_text())
            assert (f'non-thermal modeling layer: name=F.Silkscreen; type={function}; '
                    'reason=silkscreen artwork') in report['material_evidence']['risks']
        else:
            assert result.returncode != 0, function
            assert 'UNSUPPORTED' in result.stdout + result.stderr, result.stderr

# A Circle definition must not silently consume malformed or unsupported geometry.
for shape, accepted in (
        ('<Circle diameter="2"/>', True),
        ('<Circle/>', False),
        ('<Circle diameter="0"/>', False),
        ('<Circle diameter="-2"/>', False),
        ('<Circle diameter="nan"/>', False),
        ('<Circle diameter="inf"/>', False),
        ('<Circle diameter="1e999"/>', False),
        ('''<RectCenter width="2" height="4"/>''', True),
        ('<RectCenter height="4"/>', False),
        ('<RectCenter width="0" height="4"/>', False),
        ('<RectCenter width="nan" height="4"/>', False),
        ('<RectCenter width="2" height="inf"/>', False),
        ('<UnknownPrimitive/>', False)):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        manifest = generate.board(root / 'source', 'ring')
        board = root / 'source' / 'board.xml'
        dictionary = ('<DictionaryStandard><EntryStandard id="spr-test">'
                      + shape + '</EntryStandard></DictionaryStandard>')
        board.write_text(board.read_text().replace('<CadData>', '<CadData>' + dictionary))
        manifest['originals'] = [generate.file_ref(board)]
        path = root / 'source' / 'manifest.json'
        path.write_text(json.dumps(manifest))
        result = subprocess.run([sys.argv[2], '--manifest', str(path),
                                 '--output', str(root / 'out')], capture_output=True, text=True)
        assert (result.returncode == 0) == accepted, (shape, result.stdout, result.stderr)
        if not accepted:
            assert 'UNSUPPORTED' in result.stdout + result.stderr, result.stderr
        print(f'SPR definition validation: {shape} accepted={accepted}', flush=True)

# A layer instance may not resolve to an absent definition, even with valid artwork nearby.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    manifest = generate.board(root / 'source', 'ring')
    board = root / 'source' / 'board.xml'
    missing = ('<LayerFeature layerRef="L2"><Set><Pad>'
               '<Location x="3" y="3"/><StandardPrimitiveRef id="absent"/>'
               '</Pad></Set></LayerFeature>')
    board.write_text(board.read_text().replace('</Step>', missing + '</Step>'))
    manifest['originals'] = [generate.file_ref(board)]
    path = root / 'source' / 'manifest.json'
    path.write_text(json.dumps(manifest))
    result = subprocess.run([sys.argv[2], '--manifest', str(path),
                             '--output', str(root / 'out')], capture_output=True, text=True)
    assert result.returncode != 0, result.stdout + result.stderr
    assert 'UNSUPPORTED' in result.stdout + result.stderr, result.stderr
    print('SPR missing reference: absent rejected', flush=True)

# Rectangle instances preserve area under rotation and duplicate union.
for rotation, copies in ((0, 1), (90, 1), (0, 2)):
    with tempfile.TemporaryDirectory() as tmp:
        import re
        root = Path(tmp)
        manifest = generate.board(root / 'source', 'ring')
        # Isolate artwork area from the fixture's supplemental via column.
        manifest['connections'] = []
        manifest['grid_m']['x'] = [0, 6e-6]
        manifest['grid_m']['y'] = [0, 6e-6]
        board = root / 'source' / 'board.xml'
        definition = ('<DictionaryStandard><EntryStandard id="rectangle-test">'
                      '<RectCenter width="2" height="4"/>'
                      '</EntryStandard></DictionaryStandard>')
        pad = (f'<Pad padstackDefRef=""><Xform rotation="{rotation}"/><Location x="3" y="3"/>'
               '<StandardPrimitiveRef id="rectangle-test"/></Pad>')
        xml = board.read_text().replace('<CadData>', '<CadData>' + definition)
        xml = re.sub(r'<LayerFeature layerRef="L2">.*?</LayerFeature>',
                     '<LayerFeature layerRef="L2"><Set>' + pad * copies +
                     '</Set></LayerFeature>', xml)
        board.write_text(xml)
        manifest['originals'] = [generate.file_ref(board)]
        path = root / 'source' / 'manifest.json'
        path.write_text(json.dumps(manifest))
        result = subprocess.run([sys.argv[2], '--manifest', str(path),
                                 '--output', str(root / 'out')], capture_output=True, text=True)
        assert result.returncode == 0, result.stdout + result.stderr
        report = json.loads((root / 'out' / 'evidence.json').read_text())
        data = (root / 'out' / report['arrays']['fraction']['path']).read_bytes()
        fractions = struct.unpack('<' + 'd' * (len(data) // 8), data)
        assert abs(fractions[1] - 8 / 36) <= 1e-10 + 5.5e-6 * (8 / 36), fractions
        import shlex
        inventory = subprocess.check_output([sys.argv[3], str(board)], text=True)
        layer = next(shlex.split(line) for line in inventory.splitlines()
                     if line.startswith('LAYER \"L2\" '))
        area = float(next(v.split('=', 1)[1] for v in layer if v.startswith('area_m2=')))
        assert abs(area / 1e-12 - 8) <= 1e-10 + 5.5e-6 * 8, inventory
        print(f'SPR rectangle rotation={rotation} copies={copies} area=8 um2', flush=True)

# Ambiguous standard IDs must not silently select the last definition.
for second in ('<Circle diameter="4"/>', '<RectCenter width="2" height="4"/>'):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        manifest = generate.board(root / 'source', 'ring')
        board = root / 'source' / 'board.xml'
        dictionary = ('<DictionaryStandard><EntryStandard id="ambiguous">'
                      '<Circle diameter="2"/></EntryStandard>'
                      '<EntryStandard id="ambiguous">' + second +
                      '</EntryStandard></DictionaryStandard>')
        pad = ('<LayerFeature layerRef="L2"><Set><Pad padstackDefRef=""><Location x="2" y="2"/>'
               '<StandardPrimitiveRef id="ambiguous"/></Pad></Set></LayerFeature>')
        board.write_text(board.read_text().replace('<CadData>', '<CadData>' + dictionary)
                         .replace('</Step>', pad + '</Step>'))
        manifest['originals'] = [generate.file_ref(board)]
        path = root / 'source' / 'manifest.json'
        path.write_text(json.dumps(manifest))
        result = subprocess.run([sys.argv[2], '--manifest', str(path),
                                 '--output', str(root / 'out')], capture_output=True, text=True)
        assert result.returncode != 0, (second, result.stdout, result.stderr)
        assert 'UNSUPPORTED' in result.stdout + result.stderr, result.stderr
        print(f'SPR ambiguous definition rejected: {second}', flush=True)
