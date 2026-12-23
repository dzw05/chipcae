"""Evidence-only IPC PinRef inventory. Does not certify geometric connectivity."""
import argparse
import collections
import hashlib
import json
from pathlib import Path
import xml.etree.ElementTree as ET
import xml.parsers.expat as expat


def audit(path):
    parser = expat.ParserCreate(namespace_separator='}')
    stack, nodes, parents, lines = [], [], {}, {}

    def start(name, attrs):
        node = ET.Element(name.split('}')[-1], attrs)
        if stack:
            stack[-1].append(node)
            parents[node] = stack[-1]
        stack.append(node)
        nodes.append(node)
        lines[node] = parser.CurrentLineNumber

    parser.StartElementHandler = start
    parser.EndElementHandler = lambda name: stack.pop()
    with open(path, 'rb') as source:
        parser.ParseFile(source)

    def ancestor(node, tag):
        while node in parents:
            node = parents[node]
            if node.tag == tag:
                return node
        return None

    def attr(node, key):
        return node.get(key, '') if node is not None else ''

    components = collections.defaultdict(list)
    pins = collections.Counter()
    entries = collections.defaultdict(list)
    for node in nodes:
        if node.tag == 'Component':
            components[node.get('refDes', '')].append(node)
        if node.tag == 'Pin' and parents[node].tag == 'Package':
            pins[(parents[node].get('name'), node.get('number'))] += 1
        if node.tag == 'EntryStandard':
            entries[node.get('id')].append(node)
    records, issues, exceptions = [], [], []
    for node in nodes:
        if node.tag != 'PinRef':
            continue
        pad = parents.get(node)
        group, layer = ancestor(node, 'Set'), ancestor(node, 'LayerFeature')
        component, pin = node.get('componentRef', ''), node.get('pin', '')
        candidates = components[component]
        primitives = [] if pad is None else pad.findall('StandardPrimitiveRef')
        row = dict(line=lines[node], component=component, pin=pin,
                   net=attr(group, 'net'), layer=attr(layer, 'layerRef'),
                   pad_line=lines.get(pad), padstack=attr(pad, 'padstackDefRef'),
                   primitives=[dict(line=lines[p], id=p.get('id')) for p in primitives],
                   location=None if pad is None or pad.find('Location') is None
                   else dict(pad.find('Location').attrib))
        errors = []
        if len(candidates) != 1:
            errors.append('missing/ambiguous component')
        elif pins[(candidates[0].get('packageRef'), pin)] != 1:
            errors.append('missing/ambiguous package pin')
        if pad is None or pad.tag != 'Pad' or len(primitives) != 1:
            errors.append('missing/ambiguous parent pad primitive')
        elif len(entries[primitives[0].get('id')]) != 1:
            errors.append('missing/ambiguous primitive definition')
        if not row['net'] or not row['layer'] or row['location'] is None:
            errors.append('missing net/layer/location')
        # PinRef must be an attribute-only leaf before considering ownership-only semantics.
        if list(node) or set(node.attrib) != {'componentRef', 'pin'}:
            errors.append('PinRef has additional content')
        if errors:
            issues.append(dict(line=lines[node], errors=errors))
        records.append(row)
    for node in nodes:
        if node.tag == 'StandardPrimitiveRef':
            parent = parents[node]
            # Only layer artwork with no PinRef is a separate population from definitions.
            if parent.tag != 'Pad' or not parent.findall('PinRef'):
                exceptions.append(dict(line=lines[node], id=node.get('id'),
                                       parent=parent.tag, parent_line=lines[parent]))
    groups = collections.defaultdict(list)
    for row in records:
        groups[(row['component'], row['pin'], row['net'])].append(row['line'])
    duplicate = [dict(component=k[0], pin=k[1], net=k[2], lines=v)
                 for k, v in sorted(groups.items()) if len(v) > 1]
    holes = []
    spans = {n.get('name'): dict(n.find('Span').attrib) for n in nodes
             if n.tag == 'Layer' and n.find('Span') is not None}
    for node in nodes:
        if node.tag == 'Hole':
            group, layer = ancestor(node, 'Set'), ancestor(node, 'LayerFeature')
            holes.append(dict(line=lines[node], **node.attrib, net=attr(group, 'net'),
                              padstack=attr(group, 'geometry'),
                              span=spans.get(attr(layer, 'layerRef'))))
    return dict(input_sha256=hashlib.sha256(Path(path).read_bytes()).hexdigest(),
                pinref_count=len(records), unique_component_pin_net=len(groups),
                primitive_count=sum(n.tag == 'StandardPrimitiveRef' for n in nodes),
                primitive_without_pinref=exceptions, duplicates=duplicate, issues=issues,
                records=records, cross_layer_holes=holes,
                by_layer=dict(collections.Counter(r['layer'] for r in records)),
                connectivity='UNVERIFIED: inventory does not establish physical copper contact')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('layout')
    cli.add_argument('output')
    args = cli.parse_args()
    result = audit(args.layout)
    Path(args.output).write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps({k: v for k, v in result.items()
                      if k not in {'records', 'cross_layer_holes', 'primitive_without_pinref', 'duplicates', 'issues'}}))
