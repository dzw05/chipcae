"""Decode endpoint circles and report geometric unions, never thermal acceptance."""
import collections
import json
import math
from pathlib import Path
import xml.etree.ElementTree as ET
from copper_union import decode_circle, union_area


def audit_copper(layout, reconciliation, records, output):
    output = Path(output)
    definitions = collections.defaultdict(list)
    stack = []
    transformed = set()
    layer_paths = {}
    sequence = 0
    units = []
    # Streaming traversal retains only primitive definitions and Pad frame flags.
    for event, node in ET.iterparse(layout, events=('start', 'end')):
        node.tag = node.tag.split('}')[-1]
        if event == 'start':
            sequence += 1
            stack.append((sequence, node.tag))
            if node.tag == 'LayerFeature':
                layer_paths[node.get('layerRef')] = tuple(uid for uid, _ in stack)
            if node.tag == 'DictionaryStandard':
                units.append(node.get('units'))
            continue
        if node.tag == 'EntryStandard':
            definitions[node.get('id')].append(ET.fromstring(ET.tostring(node)))
        if node.tag == 'Xform':
            transformed.add(stack[-2][0])
        stack.pop()
        if node.tag not in {'Circle', 'EntryStandard'}:
            node.clear()
    inherited = {r['pad_byte']: r for r in records
                 if r['coverage_status'] == 'PARENT_PRIMITIVE_OWNERSHIP_ONLY'}
    layers = collections.defaultdict(list)
    rows, errors = [], []
    seen_sources = set()
    for item in reconciliation:
        hole = item['hole']
        for layer in item['endpoint_layers']:
            candidates = [p for p in item['candidates'] if p['layer'] == layer]
            row = dict(hole_line=item['hole_line'], hole_byte=item['hole_byte'],
                       net=hole['net'], padstack=hole['padstack'], layer=layer,
                       identity_status=item['identity_status'], primitives=[],
                       errors=list(item['errors']) + (['unsupported layer ancestor transform']
                               if transformed.intersection(layer_paths.get(layer, ())) else []))
            shapes = []
            for pad in candidates:
                network = pad['net'] or inherited.get(pad['byte'], {}).get('net')
                if network and network != hole['net']:
                    row['errors'].append('conflicting endpoint net: '+str(pad['byte']))
                    continue
                if pad['transform'] or pad['set_transform']:
                    row['errors'].append('unsupported endpoint transform: '+str(pad['byte']))
                    continue
                if not network:
                    row['errors'].append('endpoint net missing: '+str(pad['byte']))
                    continue
                for ref in pad['primitives']:
                    evidence = dict(pad_byte=pad['byte'], net=network,
                                    padstack=pad['padstack'],
                                    hole_owner=pad['padstack'] == hole['padstack'],
                                    network_source_lines=inherited.get(pad['byte'], {}).get('network_source_lines', []), **ref)
                    try:
                        entries = definitions[ref['id']]
                        if len(entries) != 1:
                            raise ValueError('missing/ambiguous shape definition')
                        shape = decode_circle(entries[0], hole)
                        shapes.append(shape)
                        evidence['disk'] = shape
                        source = ref['byte']
                        if source not in seen_sources:
                            layers[layer].append(shape)
                            seen_sources.add(source)
                    except (KeyError, ValueError) as exc:
                        row['errors'].append(str(exc)+': '+str(ref['byte']))
                    row['primitives'].append(evidence)
            row['area_sum'] = math.fsum(math.pi*r*r for _, _, r in shapes)
            row['union_area'] = union_area(shapes)
            row['removed_overlap_area'] = row['area_sum'] - row['union_area']
            row['status'] = 'FAIL' if row['errors'] or not shapes else 'PASS_COPPER_UNION_ONLY'
            rows.append(row)
            if row['status'] == 'FAIL':
                errors.append(row)
    summary = dict(scope='gross endpoint pad union before drill subtraction; not whole-board copper',
                   units=units, endpoints=len(rows), exceptions=len(errors),
                   layers={layer: dict(primitives=len(shapes),
                       area_sum=math.fsum(math.pi*r*r for _, _, r in shapes),
                       union_area=union_area(shapes)) for layer, shapes in sorted(layers.items())},
                   physical_contact='UNVERIFIED', thermal_kernel='UNVERIFIED')
    for name, data in [('endpoint-copper', rows), ('copper-exceptions', errors)]:
        with (output/(name+'.jsonl')).open('w') as stream:
            for row in data:
                stream.write(json.dumps(row)+'\n')
    (output/'copper-summary.json').write_text(json.dumps(summary, indent=2)+'\n')
    return summary
