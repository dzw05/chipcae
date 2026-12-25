"""Run the production CLI with deterministic STEP and empty-slice seams."""
import json
import shutil
import subprocess
import sys
import tempfile
from assembly_test_support import Assembly, BUILD, check, enabled

with tempfile.TemporaryDirectory() as tmp:
    a = Assembly(tmp)
    binary = a.root / 'package/bin/chipcae-import'
    binary.parent.mkdir(parents=True)
    shutil.copy2(sys.argv[1], binary)
    assets = a.root / 'package/share/chipcae'
    shutil.copytree(BUILD / 'import-assets', assets)
    protocol = assets / 'protocol/errors.yaml'
    protocol.write_text('\n'.join(line for line in protocol.read_text().splitlines()
                                  if 'name: IMPORT_CONFIRMATION_REQUIRED' not in line))
    a.document['parts_from_step'] = {
        'step': 'test.step', 'frame': 'step', 'origin': [0, 0, 0], 'bodies': {}}
    a.save()
    def run(*args):
        return subprocess.run([str(binary), '--assembly', str(a.root / 'assembly.json'),
                               '-o', str(a.output), *args], cwd=a.root,
                              capture_output=True, text=True)
    check(run(), 6)
    assert not a.output.exists()
    assert a.defects()['code'] == 'IMPORT_CONFIRMATION_REQUIRED'
    assert a.import_report()['defects'][0]['defect_id'] == 'unmapped/unmapped-body'
    assert a.import_report()['defects'][0]['tier'] == 'B'
    assert a.import_report()['defects'][0]['reason'] == 2  # PART_UNMAPPED
    check(run('--accept-b-tier'), 0)
    stack = a.stack()
    assert [layer['name'] for layer in stack['layers']] == ['F.Cu', 'Core', 'B.Cu']
    assert not any(layer.get('regions') for layer in stack['layers'])
    a.output.unlink()
    check(run('--accept', str(a.accept(['unmapped/unmapped-body']))), 0)
    a.stack()

    # The reader seam has no shape: real slicing rejects the mapped body,
    # and accepting B-tier defects cannot confirm this C-tier failure.
    a.output.unlink()
    a.document.pop('parts_from_step')
    a.part('lid', body='unmapped-body')
    check(run('--accept-b-tier'), 7)
    assert not a.output.exists()
    assert a.defects()['code'] == 'IMPORT_REJECTED'
    assert any(d['tier'] == 'C' and d['reason'] == (3 if enabled('OCCT') else 8)
               and d['defect_id'].startswith('lid/') for d in a.import_report()['defects'])

    # A slicer returning neither slabs nor defects must still reject the part.
    a.document['parts'] = []
    a.part('empty', step='empty.step', body='empty-body')
    for args in ((), ('--accept-b-tier',),
                 ('--accept', str(a.accept(['empty/no_slabs'])))):
        check(run(*args), 7)
        assert not a.output.exists()
        defects = a.defects()
        assert defects['code'] == 'IMPORT_REJECTED'
        assert len(defects['defects']) == 1
        assert defects['defects'][0]['defect_id'] == 'empty/no_slabs'
        assert defects['defects'][0]['tier'] == 'C'
        report = a.import_report()
        assert len(report['defects']) == 1
        assert report['defects'][0]['defect_id'] == 'empty/no_slabs'
        assert report['defects'][0]['tier'] == 'C'

    # Assembly alone translates report publication failure to INTERNAL.
    check(run('--accept-b-tier', '--report', str(a.root)), 1)
    assert not a.output.exists()

    # Synthetic IPC mask must survive assembly export and resolve as an attach target.
    a.document['parts'] = []
    board = a.root / 'board.xml'
    xml = board.read_text().replace('<Stackup>', '<Layer name="B.Mask" layerFunction="SOLDERMASK" side="BOTTOM"/><Stackup>')
    xml = xml.replace('</StackupGroup>', '<StackupLayer layerOrGroupRef="B.Mask" thickness="0.010" sequence="3"/></StackupGroup>')
    board.write_text(xml)
    (a.root / 'map.json').write_text(json.dumps({
        'FR4': 'fr4_eq', 'copper': 'copper', 'layer:B.Mask': 'fr4_eq'}))
    a.save()
    check(run("--accept-b-tier"), 0)
    assert [layer['name'] for layer in a.stack()['layers']] == ['F.Cu', 'Core', 'B.Cu', 'B.Mask']
    assert a.stack()['layers'][3]['source_side'] == 'BOTTOM'
    assert a.stack()['layers'][0]['source_side'] == 'INTERNAL'
    before_side_change = a.stack()
    # Change only source metadata: layer order and numeric placement stay fixed.
    board.write_text(board.read_text().replace('side="BOTTOM"', 'side="TOP"'))
    check(run('--accept-b-tier'), 0)
    assert a.stack()['layers'][3]['source_side'] == 'TOP'
    after_side_change = a.stack()
    after_side_change['layers'][3]['source_side'] = 'BOTTOM'
    assert after_side_change == before_side_change
    board.write_text(board.read_text().replace(' side="TOP"', ''))
    check(run('--accept-b-tier'), 0)
    assert 'source_side' not in a.stack()['layers'][3]
    a.output.unlink()
    part = a.part('mask-attached', step='empty.step', body='empty-body')
    part['placement']['attach'] = 'layer:B.Mask@top'
    a.save()
    check(run(), 7)
    # The empty-slice failure proves attach lookup passed without manufacturing geometry.
    assert any(d['defect_id'] == 'mask-attached/no_slabs' for d in a.defects()['defects'])
