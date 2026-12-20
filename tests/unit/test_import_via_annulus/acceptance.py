"""Synthetic I1 via acceptance: CLI artifacts and independent analytic expectations."""
import hashlib
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time

SOURCE = Path(os.environ['CHIPCAE_SOURCE_DIR'])
BUILD = Path(os.environ['CHIPCAE_BINARY_DIR'])
EXE = Path(os.environ['CHIPCAE_IMPORT_EXE'])
HERE = Path(__file__).parent
FIXTURE = (SOURCE / 'tests/integration/ecad/data/kicad_like/via_plating_mixed.xml').read_text()
PAIR = 'via_plating_thickness_m@F.Cu|B.Cu'
SOURCE_KEY = 'via_plating_thickness_source'
REF = 'synthetic explicit wall'
BASE = {'copper': 'copper', 'FR4': 'fr4_eq', 'layer:F.Cu': 'copper',
        'layer:B.Cu': 'copper', 'layer:DIELECTRIC_1': 'fr4_eq'}
PREFIXES = ['invalid material map: via_plating_standard is not supported: ',
            'invalid material map: multiple via_plating_thickness_m keys match via ',
            'invalid material map: via plating thickness >= hole radius: via ']
# OCCT's non-system prefix uses the same runtime path as the existing assembly tests.
for line in (BUILD / 'CMakeCache.txt').read_text().splitlines():
    if line.startswith('OpenCASCADE_DIR:') and not line.endswith('NOTFOUND'):
        os.environ['LD_LIBRARY_PATH'] = str(Path(line.split('=', 1)[1]).parents[1]) + ':' + os.environ.get('LD_LIBRARY_PATH', '')


def xml(holes=((.5, None, ''),), extra_layers=False):
    """diameter in mm, optional file wall in mm, source name; no implementation helpers."""
    layers = [('F.Cu', 'CONDUCTOR', .035), ('DIELECTRIC_1', 'DIELPREG', .1), ('B.Cu', 'CONDUCTOR', .030)]
    if extra_layers:
        layers += [('DIELECTRIC_2', 'DIELPREG', .1), ('C.Cu', 'CONDUCTOR', .035)]
    declarations = ''.join(f'<Layer name="{n}" layerFunction="{f}"/>' for n, f, _ in layers)
    stack = ''.join(f'<StackupLayer layerOrGroupRef="{n}" thickness="{t}"/>' for n, _, t in layers)
    drills = ''
    features = ''
    for i, (diameter, wall, name) in enumerate(holes):
        end = 'C.Cu' if extra_layers and i % 2 else 'B.Cu'
        start = 'B.Cu' if extra_layers and i % 2 else 'F.Cu'
        # For mixed-metal test, reversed span also crosses DIELECTRIC_1.
        if extra_layers and i == 1:
            start, end = 'B.Cu', 'F.Cu'
        drills += f'<Layer name="d{i}" layerFunction="DRILL"><Span fromLayer="{start}" toLayer="{end}"/>'
        if wall is not None:
            drills += f'<SpecRef id="p{i}"/>'
        drills += '</Layer>'
        if wall is not None:
            drills += f'<Spec name="p{i}"><General type="MATERIAL"><Property name="PLATING_THICKNESS" value="{wall}" unit="MILLIMETER"/></General></Spec>'
        features += f'<LayerFeature layerRef="d{i}"><Set><Hole name="{name}" diameter="{diameter}" platingStatus="VIA" x="{1+2*i}" y="1"/></Set></LayerFeature>'
    return f'<IPC-2581><Ecad><CadData>{declarations}<Stackup><StackupGroup name="S">{stack}</StackupGroup></Stackup>{drills}<Step name="board"><Profile><Polygon><PolyBegin x="0" y="0"/><PolyStepSegment x="10" y="0"/><PolyStepSegment x="10" y="5"/><PolyStepSegment x="0" y="5"/></Polygon></Profile>{features}</Step></CadData></Ecad></IPC-2581>'


def check(p, expected):
    assert p.returncode == expected, (expected, p.returncode, p.stdout, p.stderr)


def run(root, text=FIXTURE, mapping=None, accept=True, expected=0, raw_map=None, env=None):
    root.mkdir(parents=True, exist_ok=True)
    (root / 'board.xml').write_text(text)
    values = dict(BASE)
    if mapping:
        values.update(mapping)
    (root / 'map.json').write_text(raw_map if raw_map is not None else json.dumps(values))
    args = [str(EXE), 'board.xml', '-o', 'stack.json', '--polyset', 'polyset.json',
            '--material-map', 'map.json', '--report', 'defects.json']
    if accept:
        args += ['--accept-b-tier']
    start = time.perf_counter()
    p = subprocess.run(args, cwd=root, text=True, capture_output=True, env=env, timeout=60)
    check(p, expected)
    elapsed = time.perf_counter() - start
    if expected:
        assert not (root / 'stack.json').exists() and not (root / 'polyset.json').exists()
        return json.loads((root / 'defects.json').read_text()), p
    stack = json.loads((root / 'stack.json').read_text())
    report = json.loads((root / 'import_layers.json').read_text())
    dbu, polys = polyset(root / 'polyset.json')
    print(f'measured CLI wall {elapsed:.6f} s')
    return stack, report, dbu, polys


def polyset(path):
    data = path.read_bytes()
    assert data[:8] == b'CCPOLY01'
    dbu, count = struct.unpack_from('<dI', data, 8)
    p = 20
    result = {}
    for _ in range(count):
        size, = struct.unpack_from('<I', data, p)
        p += 4
        name = data[p:p+size].decode()
        p += size
        nr, = struct.unpack_from('<I', data, p)
        p += 4
        offsets = struct.unpack_from('<'+'q'*(nr+1), data, p)
        p += 8*(nr+1)
        points = [struct.unpack_from('<qq', data, p+16*i) for i in range(offsets[-1])]
        p += 16*offsets[-1]
        result[name] = [points[a:b] for a, b in zip(offsets, offsets[1:])]
    assert p == len(data)
    return dbu, result


def area(ring):
    return sum(x*v-u*y for (x,y),(u,v) in zip(ring, ring[1:]+ring[:1])) / 2


def close(actual, expected, rel=1e-4, absolute=0):
    assert abs(actual-expected) <= max(absolute, rel*abs(expected)), (actual, expected)


def layer(result, count, expected_area, source=None):
    stack, report, dbu, polys = result
    close(dbu, 1e-7, rel=1e-15)
    l = next(l for l in stack['layers'] if l['name'] == 'DIELECTRIC_1')
    assert l['kind'] == 'Patterned' and l['material'] == 'fr4_eq'
    assert l['copper'] == {'metal': 'copper', 'orientation': 'vertical',
                           'polygons': {'file': 'polyset.json', 'layer': 'DIELECTRIC_1'}}
    rings = polys['DIELECTRIC_1']
    assert len(rings) == count
    assert all(area(r) != 0 for r in rings)
    close(sum(map(area, rings))*dbu*dbu, expected_area)
    row = next(l for l in report['layers'] if l['name'] == 'DIELECTRIC_1')
    assert row['via_annulus_count'] == sum(area(r)>0 for r in rings)
    if source:
        assert row['via_plating_source'] == source
    for other in report['layers']:
        if other['name'] != 'DIELECTRIC_1':
            assert not any(k.startswith('via_') for k in other)
    keys = [k for k in row if k.startswith('via_')]
    order = ['via_ring_vertex_deviation_m', 'via_plating_source', 'via_plating_thickness_m',
             'via_annulus_count', 'via_plating_reference', 'via_plating_note']
    assert keys == [k for k in order if k in row]
    return row, rings


def reject(root, mapping, reason=None, text=FIXTURE, suffix=None):
    result, _ = run(root, text, mapping, expected=7)
    assert result['code'] == 'IMPORT_REJECTED', result
    message = result['message']
    if reason is not None:
        assert message.startswith(PREFIXES[reason]), message
        if suffix is not None:
            assert message == PREFIXES[reason] + suffix, message
    else:
        assert message.startswith('invalid material map:'), message
    return message


def main(case, root):
    pair = {PAIR: 2.5e-5, SOURCE_KEY: REF}
    if case == 'file_thickness':
        row, _ = layer(run(root/'ok'), 6, 9.047786842338597e-8, 'file')
        assert row['via_plating_reference'] == ['file:plating']
        close(row['via_plating_thickness_m'], 2e-5, rel=1e-15)
        assert 'via_plating_note' not in row
        run(root/'unconfirmed', accept=False, expected=6)
        report = json.loads((root/'ok/import_report.json').read_text())
        assert any(d['defect_id'] == 'board/via_plating_missing/F.Cu-B.Cu' for d in report['defects'])
        # Existing artwork must scale with the single fine-grid file.
        feature = '<LayerFeature layerRef="F.Cu"><Set><Polygon><PolyBegin x="1" y="2"/><PolyStepSegment x="2" y="2"/><PolyStepSegment x="2" y="3"/><PolyStepSegment x="1" y="3"/></Polygon></Set></LayerFeature>'
        text = FIXTURE.replace('</Step>', feature+'</Step>')
        fine = run(root/'fine', text)
        coarse = run(root/'coarse', re.sub('<Property name="PLATING_THICKNESS"[^>]*/>', '', text))
        for name in ('F.Cu', 'B.Cu'):
            assert [[(x*fine[2], y*fine[2]) for x,y in r] for r in fine[3][name]] == [[(x*coarse[2], y*coarse[2]) for x,y in r] for r in coarse[3][name]]
        assert all(l.get('copper', {}).get('polygons', {}).get('file', 'polyset.json') == 'polyset.json' for l in fine[0]['layers'])
    elif case in ('map_key_pair', 'global_key'):
        global_ = case == 'global_key'
        mapping = {'via_plating_thickness_m': 2e-5, SOURCE_KEY: REF} if global_ else pair
        row, _ = layer(run(root/'ok', mapping=mapping), 10, 1.5079644737230997e-7 if global_ else 1.6509069394614356e-7, 'mixed')
        assert row['via_plating_reference'] == ['file:plating', 'map:'+REF]
        assert row['via_plating_note'] == '壁厚来自映射、近似'
        if global_:
            assert row['via_plating_thickness_m'] == 2e-5
            reject(root/'source_missing', {'via_plating_thickness_m': 2e-5})
        else:
            assert 'via_plating_thickness_m' not in row
        assert not json.loads((root/'ok/import_report.json').read_text())['defects']
        # Escaped JSON key suffixes are matched after decoding; reference bytes survive reports.
        reference = 'explicit \"source\" \u00b5m'
        values = dict(BASE, **{PAIR+'#5e-4':2.5e-5,SOURCE_KEY:reference})
        raw = json.dumps(values).replace('#5e-4', '#\\u0035e-4')
        special, _ = layer(run(root/'escaped',raw_map=raw),10,1.6509069394614356e-7)
        assert special['via_plating_reference']==['file:plating','map:'+reference]
    elif case == 'map_key_pair_diameter':
        text = xml(((.5,None,''),(.3,None,''),(.4,None,'')))
        for i, spelling in enumerate(('0.0005','5e-4','5E-04','0.000500')):
            row, rings = layer(run(root/f'valid{i}', text, {PAIR+'#'+spelling:2.5e-5, PAIR+'#0.0003':1e-4, PAIR:2e-5, SOURCE_KEY:REF}), 6, 1.240143700004571e-7, 'map')
            assert 'via_plating_thickness_m' not in row
            for r, expected in zip(rings[1::2], (.000225,.00005,.00018)):
                close(math.sqrt(abs(area(r))*1e-14/math.pi), expected, absolute=1e-7)
        invalid = ('abc','+0.0005','00.0005','.0005','0.0005.',' 0.0005','0.0005 ','0.0005x','NaN','0','-0','-0.0005','1e9999','1e-9999','0.0007')
        for i, spelling in enumerate(invalid):
            reject(root/f'invalid{i}', {PAIR+'#'+spelling:2e-5,SOURCE_KEY:REF}, text=text)
        # Ordinary decimal matching interval, including under a non-C process locale.
        for i, value in enumerate(('0.0005004','0.0004996')):
            run(root/f'near{i}', xml(), {PAIR+'#'+value:2e-5,SOURCE_KEY:REF}, env=dict(os.environ, LC_ALL='de_DE.UTF-8'))
        for i, value in enumerate(('0.0005006','0.0004994')):
            reject(root/f'far{i}', {PAIR+'#'+value:2e-5,SOURCE_KEY:REF}, text=xml())
        # Duplicate identical JSON members retain the final value.
        raw = json.dumps(dict(BASE, **{SOURCE_KEY:REF}))[:-1] + f',"{PAIR}#0.0005":0.00025,"{PAIR}#0.0005":0.000025}}'
        layer(run(root/'duplicate', raw_map=raw), 10, 1.6509069394614356e-7)

    elif case == 'map_thickness_ge_radius':
        for i, (key, wall) in enumerate(((PAIR,2.5e-4),(PAIR,2.6e-4),(PAIR+'#0.0005',2.5e-4))):
            reject(root/f'radius{i}', {key:wall,SOURCE_KEY:REF}, 2, suffix='#3 key '+key)
        for i, wall in enumerate((2.465e-4,2.4625e-4)):
            reject(root/f'493-{i}', {PAIR:wall,SOURCE_KEY:REF}, 2, xml(((.493,None,'via-493'),)), 'via-493 key '+PAIR)
        result = run(root/'493-ok', xml(((.493,None,'via-493'),)), {PAIR:2.4595e-4,SOURCE_KEY:REF})
        _, rings = layer(result, 2, 1.9088928788380867e-7)
        assert area(rings[1]) < 0  # API test checks the unquantized 0.55um radius.
        layer(run(root/'near-ok', mapping={PAIR:2.4e-4,SOURCE_KEY:REF}),10,3*math.pi*(.00025**2-.00023**2)+2*math.pi*(.00025**2-.00001**2))
        layer(run(root/'file-wins',xml(((.5,.3,''),)),{PAIR:2.6e-4,SOURCE_KEY:REF}),1,1.9634954084936208e-7)
    elif case == 'map_key_multi_match':
        for i, spelling in enumerate(('5e-4','0.0005004')):
            keys = [PAIR+'#0.0005',PAIR+'#'+spelling]
            reject(root/f'multi{i}', {keys[0]:2.5e-5, keys[1]:2e-5,SOURCE_KEY:REF}, 1, suffix='#0: '+', '.join(sorted(keys)))
        layer(run(root/'single',mapping={PAIR+'#0.0005':2.5e-5,SOURCE_KEY:REF}),10,1.6509069394614356e-7)
    elif case == 'standard_key_rejected':
        for i, (key, value) in enumerate((('via_plating_standard','ipc6012-class2'),('via_plating_standard',''),('via_plating_standard',1),('via_plating_standard@F.Cu|B.Cu','x'),('via_plating_standard@','x'),('via_plating_standard@F.Cu|B.Cu#0.0005','x'),('via_plating_standard',{}),('via_plating_standard',None))):
            reject(root/str(i),{key:value,SOURCE_KEY:REF},0,suffix=key)
        layer(run(root/'control'),6,9.047786842338597e-8)
    elif case == 'reject_reason_order':
        multi = {PAIR+'#0.0005':2.5e-4,PAIR+'#5e-4':2.5e-4,SOURCE_KEY:REF}
        reject(root/'ab', dict(multi,via_plating_standard='x'),0,suffix='via_plating_standard')
        reject(root/'ac', {PAIR:2.5e-4,SOURCE_KEY:REF,'via_plating_standard':'x'},0,suffix='via_plating_standard')
        reject(root/'bc',multi,1,suffix='#0: '+', '.join(sorted(k for k in multi if '#' in k)))
        unmatched = PAIR + '#0.0007'
        # A later ambiguous hole outranks an earlier thick wall. Both outrank unused keys.
        combined = {**multi, PAIR:2.5e-4, unmatched:2e-5}
        holes = xml(((.4,None,'thick'),(.5,None,'ambiguous')))
        reject(root/'standard-unmatched', dict(combined, via_plating_standard='x'), 0,
               holes, 'via_plating_standard')
        reject(root/'multi-unmatched', combined, 1, holes,
               'ambiguous: '+', '.join(sorted(k for k in multi if '#' in k)))
        reject(root/'thick-unmatched', {PAIR:2.5e-4, unmatched:2e-5, SOURCE_KEY:REF}, 2,
               suffix='#3 key '+PAIR)
        message = reject(root/'unmatched', {**pair, unmatched:2e-5})
        assert message == 'invalid material map: via diameter key matches no hole: ' + unmatched, message
        reject(root/'pending',{PAIR:2.5e-4,SOURCE_KEY:REF},2,xml(((.5,None,''),(.5,None,''))),'#0 key '+PAIR)
        reject(root/'named',{PAIR:2.5e-4,SOURCE_KEY:REF},2,xml(((.5,None,'v'),(.5,None,''))),'v key '+PAIR)
        reject(root/'duplicate',{PAIR:2.5e-4,SOURCE_KEY:REF},2,xml(((.5,.02,'v'),(.5,None,'v'))),'v#1 key '+PAIR)
        # Pending first, file second: report the first source encounter across both lists.
        reject(root/'source-order', multi,1,xml(((.5,None,'pending'),(.5,.02,'file'))),'pending: '+', '.join(sorted(k for k in multi if '#' in k)))
    elif case == 'priority':
        layer(run(root/'ok',mapping=dict(pair,via_plating_thickness_m=1e-5)),10,1.6509069394614356e-7)
    elif case == 'no_default':
        layer(run(root/'mixed'),6,9.047786842338597e-8)
        result = run(root/'missing',xml(((.5,None,''),(.5,None,''))))
        assert not result[3]['DIELECTRIC_1']
        row = next(l for l in result[1]['layers'] if l['name']=='DIELECTRIC_1')
        assert not any(k.startswith('via_') for k in row)
        for i, val in enumerate((0,-1,'0.00002',None)):
            reject(root/f'invalid{i}',{PAIR:val,SOURCE_KEY:REF})
    elif case == 'solid':
        layer(run(root/'solid',xml(((.5,.3,''),))),1,1.9634954084936208e-7,'file')
    elif case == 'radius_sweep':
        for d in (10,20,40,60,80,100,125,200,500):
            for t in (5,20):
                ro, ri = d*5e-7,max(0,d*5e-7-t*1e-6)
                result = run(root/f'{d}-{t}',xml(((d/1000,t/1000,''),)))
                _, rings = layer(result,1+(ri>0),math.pi*(ro*ro-ri*ri))
                for ring,radius in zip(rings,(ro,ri)):
                    want = max(8,min(64,4*math.ceil(math.pi*math.sqrt(2*radius/(3e-7))/4)))
                    assert len(ring)==want,(d,t,len(ring),want)
    elif case == 'orientation':
        _, rings = layer(run(root/'ok',mapping=pair),10,1.6509069394614356e-7)
        assert all(area(r)>0 for r in rings[::2]) and all(area(r)<0 for r in rings[1::2])
    elif case == 'n_template':
        result = run(root/'ok',mapping=pair)
        row, rings = layer(result,10,1.6509069394614356e-7)
        deviations = row['via_ring_vertex_deviation_m']
        assert len(deviations)==3
        for entry, radius in zip(deviations,(.000225,.000230,.000250)):
            assert set(entry)=={'radius_m','n','max_deviation_m'}
            close(entry['radius_m'],radius,rel=1e-15)
            assert entry['n']==64 and entry['max_deviation_m']>5e-8
            index = {225:7,230:1,250:0}[round(radius*1e6)]
            cx,cy = ((0,40000) if index==7 else (0,10000))
            deviation = max(abs(math.hypot(x-cx,y-cy)*result[2]-radius) for x,y in rings[index])
            close(entry['max_deviation_m'],deviation,rel=0,absolute=1e-15)
        small = run(root/'small',xml(((.04,.03,''),)))
        row,_ = layer(small,1,math.pi*(20e-6)**2)
        assert 'via_ring_vertex_deviation_m' not in row
    elif case == 'copper_base_onoff':
        for i, extras in enumerate(({}, {'copper_base@F.Cu':'base_eq','copper_base@B.Cu':'other_eq'})):
            on = run(root/f'on{i}',mapping=extras)
            off = run(root/f'off{i}',re.sub('<Property name="PLATING_THICKNESS"[^>]*/>','',FIXTURE),extras)
            assert [l['material'] for l in on[0]['layers']]==[l['material'] for l in off[0]['layers']]
        text = xml(((.5,.02,'blind'),(.5,.02,'through')),True).replace('fromLayer=\"B.Cu\" toLayer=\"F.Cu\"','fromLayer=\"F.Cu\" toLayer=\"C.Cu\"')
        for i, extras in enumerate(({}, {'copper_base@F.Cu':'base_eq','copper_base@B.Cu':'other_eq'})):
            mapping = dict(extras, **{'layer:C.Cu':'copper','layer:DIELECTRIC_2':'fr4_eq'})
            on = run(root/f'blind-through-on{i}', text, mapping)
            off = run(root/f'blind-through-off{i}', re.sub('<Property name=\"PLATING_THICKNESS\"[^>]*/>','',text), mapping)
            assert [l['material'] for l in on[0]['layers']]==[l['material'] for l in off[0]['layers']]
            for name in ('DIELECTRIC_1','DIELECTRIC_2'):
                copper = next(l for l in on[0]['layers'] if l['name']==name)['copper']
                assert copper['orientation']=='vertical'
    elif case == 'bytes_unchanged':
        inputs = {'board_2layer':(SOURCE/'tests/integration/ecad/data/board_2layer.xml').read_text(),
                  'board_4layer':(SOURCE/'tests/integration/ecad/data/board_4layer.xml').read_text(),
                  'via_missing_only':re.sub('<Property name="PLATING_THICKNESS"[^>]*/>','',FIXTURE)}
        for name,text in inputs.items():
            run(root/name,text)
            want = (HERE/'data/bytes_unchanged'/f'{name}.sha256').read_text().splitlines()
            got = [hashlib.sha256((root/name/f).read_bytes()).hexdigest()+'  '+f for f in ('stack.json','polyset.json')]
            assert got==want,(name,got,want)
    elif case == 'mixed_metal':
        text = xml(((.5,.02,''),(.5,.02,'')),True)
        # Add a pending hole so a B defect is present alongside the mixed-metal C defect.
        text = text.replace('</Step>', '<LayerFeature layerRef=\"d0\"><Set><Hole name=\"pending\" diameter=\"0.5\" platingStatus=\"VIA\" x=\"7\" y=\"1\"/></Set></LayerFeature></Step>')
        text = text.replace('<Layer name=\"d0\" layerFunction=\"DRILL\"><Span fromLayer=\"F.Cu\" toLayer=\"B.Cu\"/><SpecRef id=\"p0\"/></Layer>', '<Layer name=\"d0\" layerFunction=\"DRILL\"><Span fromLayer=\"F.Cu\" toLayer=\"B.Cu\"/></Layer>')
        # Keep a file-plated F.Cu hole on its own drill layer and one B.Cu-sourced hole.
        text = text.replace('</Stackup>', '</Stackup><Layer name=\"dfile\" layerFunction=\"DRILL\"><Span fromLayer=\"F.Cu\" toLayer=\"B.Cu\"/><SpecRef id=\"p0\"/></Layer>')
        text = text.replace('<LayerFeature layerRef=\"d0\">', '<LayerFeature layerRef=\"dfile\">', 1)
        mapping = {'layer:B.Cu':'silver','layer:C.Cu':'copper','layer:DIELECTRIC_2':'fr4_eq'}
        for i, accept in enumerate((False,True)):
            run(root/str(i), text, mapping, accept=accept, expected=7)
            report = json.loads((root/str(i)/'import_report.json').read_text())
            matches = [d for d in report['defects'] if d['defect_id']=='board/ViaMixedMetal%3ADIELECTRIC_1/0']
            assert any(d['tier']=='B' for d in report['defects']), report
            assert len(matches)==1,matches
            d=matches[0]
            assert d['tier']=='C' and d['kind']=='IMPORT_UNSUPPORTED_ELEMENT'
            assert d['dimension']=='element' and d['size']==1
            assert d['suggestion']=='unsupported geometry must be modeled before import'
            assert d['rejection_reason']=='tier C defect is rejected'
            assert not (root/str(i)/'import_layers.json').exists()
    elif case == 'copper_fraction_py':
        run(root/'ok',xml(((.5,.02,''),)))
        p=subprocess.run([sys.executable,str(SOURCE/'tools/stack/copper_fraction.py'),str(root/'ok/stack.json'),'-o',str(root/'fraction.json')],text=True,capture_output=True)
        check(p,0)
        l=json.loads((root/'fraction.json').read_text())['layers'][1]
        assert l['copper']['orientation']=='vertical'
    elif case == 'assembly_part_overlap':
        sys.path.insert(0,str(SOURCE/'tests/integration/import_assembly'))
        from assembly_test_support import Assembly
        for name in ('DIELECTRIC_1','F.Cu'):
            dest=root/name
            dest.mkdir()
            a=Assembly(dest)
            a.boxes()
            (dest/'board.xml').write_text(FIXTURE)
            (dest/'map.json').write_text(json.dumps(dict(BASE,**pair)))
            a.document['parts'][0]['placement']={'frame':'step','origin':[0,0,5e-5 if name=='DIELECTRIC_1' else 0]}
            a.save()
            check(a.run(),7)
            assert not a.output.exists()
            # The single box starts in the target layer, so its first slice is index 0.
            expected_id = 'lid#0#0#0/copper_layer/' + name
            defects = [d for d in a.import_report()['defects'] if d['defect_id'] == expected_id]
            assert len(defects) == 1, a.import_report()
            for d in defects:
                assert d['tier']=='C' and d['reason']==5  # DefectReason::PART_OVERLAP in I3 1.0
                assert d['rejection_reason']=='tier C defect is rejected'
                assert name in d['details']
    else:
        raise AssertionError(case)


if __name__=='__main__':
    with tempfile.TemporaryDirectory(prefix='via-annulus-',dir=Path.cwd()) as tmp:
        main(sys.argv[1],Path(tmp))
