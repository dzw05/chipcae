"""Evidence-only IPC PinRef inventory. Does not certify geometric connectivity."""
import argparse
import collections
import hashlib
import json
from pathlib import Path
import xml.etree.ElementTree as ET
import xml.parsers.expat as expat


def reconcile_endpoints(holes, primitives):
    """Reconcile normalized record identities, NOT geometric contact or copper union.

    Coordinates must already share units/frame; layers must be verified hole
    endpoints. Source line IDs must uniquely identify original XML records.
    A pair is two distinct records, not proof of their physical coverage.
    """
    from decimal import Decimal, InvalidOperation

    def key(row, layer):
        if any(not row.get(k) for k in ('net', 'padstack')) or not layer:
            raise ValueError('missing endpoint identity')
        try:
            xy = tuple(Decimal(str(row[k])) for k in ('x', 'y'))
        except (KeyError, InvalidOperation, ValueError) as exc:
            raise ValueError('invalid endpoint coordinates') from exc
        if not all(v.is_finite() for v in xy):
            raise ValueError('nonfinite endpoint coordinates')
        return row['net'], row['padstack'], *xy, layer

    index = collections.defaultdict(list)
    source_counts = collections.Counter(p['line'] for p in primitives)
    if len({h['line'] for h in holes}) != len(holes):
        raise ValueError('duplicate hole source')
    for primitive in primitives:
        index[key(primitive, primitive.get('layer'))].append(primitive['line'])
    owners = collections.defaultdict(set)
    hole_keys = []
    for hole in holes:
        if not hole.get('layers') or len(set(hole['layers'])) != len(hole['layers']):
            raise ValueError('missing/duplicate endpoint layers')
        keys = [key(hole, layer) for layer in hole['layers']]
        hole_keys.append(keys)
        for k in keys:
            owners[k].add(hole['line'])
    results = []
    for hole, keys in zip(holes, hole_keys):
        endpoints, errors = {}, []
        pair = False
        for k in keys:
            candidates = index[k]
            endpoints[k[-1]] = sorted(candidates)
            if len(candidates) == 2 and len(set(candidates)) == 2:
                pair = True
            if len(candidates) > 2:
                errors.append('ambiguous endpoint')
            if any(source_counts[c] != 1 for c in candidates):
                errors.append('duplicate primitive source')
            if candidates and len(owners[k]) > 1:
                errors.append('endpoint shared by holes')
        if not pair:
            errors.append('no endpoint pair')
        results.append(dict(hole_line=hole['line'], net=hole['net'],
                            padstack=hole['padstack'], endpoints=endpoints,
                            errors=sorted(set(errors))))
    return results


def audit(path):
    parser = expat.ParserCreate(namespace_separator='}')
    stack, nodes, parents, lines, offsets = [], [], {}, {}, {}

    def start(name, attrs):
        node = ET.Element(name.split('}')[-1], attrs)
        if stack:
            stack[-1].append(node)
            parents[node] = stack[-1]
        stack.append(node)
        nodes.append(node)
        lines[node] = parser.CurrentLineNumber
        offsets[node] = parser.CurrentByteIndex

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
    # Only explicit net assignments at the identical component/pin/location
    # may supply electrical ownership. This does not infer physical contact.
    from decimal import Decimal, InvalidOperation

    def pin_key(node):
        pad = parents.get(node)
        loc = None if pad is None else pad.find('Location')
        # Unnormalized transforms must not establish a same-position match.
        current = pad
        while current is not None:
            if current.find('Xform') is not None:
                return None
            current = parents.get(current)
        try:
            xy = tuple(Decimal(loc.get(k, 'NaN')) for k in ('x', 'y'))
            if not all(v.is_finite() for v in xy):
                return None
        except (AttributeError, InvalidOperation):
            return None
        return node.get('componentRef'), node.get('pin'), xy

    explicit_networks = collections.defaultdict(lambda: collections.defaultdict(list))
    for node in nodes:
        if node.tag == 'PinRef':
            key = pin_key(node)
            net = attr(ancestor(node, 'Set'), 'net')
            if key is not None and net:
                explicit_networks[key][net].append(lines[node])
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
                   pad_line=lines.get(pad), pad_byte=offsets.get(pad), padstack=attr(pad, 'padstackDefRef'),
                   primitives=[dict(line=lines[p], id=p.get('id')) for p in primitives],
                   location=None if pad is None or pad.find('Location') is None
                   else dict(pad.find('Location').attrib))
        row['byte'] = offsets[node]
        row['direct_net'] = row['net']
        networks = explicit_networks.get(pin_key(node), {})
        row['network_source_lines'] = []
        if not row['net'] and len(networks) == 1:
            row['net'], sources = next(iter(networks.items()))
            row['network_source_lines'] = sorted(sources)
        row['coverage_status'] = 'UNVERIFIED'
        row['definition_lines'] = [lines[e] for p in primitives for e in entries[p.get('id')]]
        errors = []
        if len(networks) > 1:
            errors.append('conflicting explicit networks at component/pin/location')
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
        if not errors:
            row['coverage_status'] = 'PARENT_PRIMITIVE_OWNERSHIP_ONLY'
        if errors:
            issues.append(dict(line=lines[node], errors=errors))
        records.append(row)
    for node in nodes:
        if node.tag == 'StandardPrimitiveRef':
            parent = parents[node]
            # Only layer artwork with no PinRef is a separate population from definitions.
            if parent.tag != 'Pad' or not parent.findall('PinRef'):
                exceptions.append(dict(line=lines[node], id=node.get('id'),
                                       parent=parent.tag, parent_line=lines[parent], byte=offsets[node],
                                       definition_lines=[lines[e] for e in entries[node.get('id')]],
                                       parent_attributes=dict(parent.attrib)))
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
    # Source byte offsets distinguish records even for single-line exports.
    from decimal import Decimal, InvalidOperation
    def position(attrs):
        try:
            xy = tuple(Decimal(attrs[k]) for k in ('x', 'y'))
            return xy if all(v.is_finite() for v in xy) else None
        except (KeyError, InvalidOperation):
            return None

    pad_index = collections.defaultdict(list)
    for node in nodes:
        if node.tag != 'Pad':
            continue
        group, layer = ancestor(node, 'Set'), ancestor(node, 'LayerFeature')
        loc = node.find('Location')
        xy = position(loc.attrib) if loc is not None else None
        if xy is None:
            continue
        pad_index[xy].append(dict(
            line=lines[node], byte=offsets[node], net=attr(group, 'net'),
            padstack=node.get('padstackDefRef', ''), layer=attr(layer, 'layerRef'),
            transform=[dict(x.attrib) for x in node.findall('Xform')],
            set_transform=[] if group is None else [dict(x.attrib) for x in group.findall('Xform')],
            primitives=[dict(line=lines[x], byte=offsets[x], **x.attrib)
                        for x in node.findall('StandardPrimitiveRef')]))
    reconciliation = []
    for node, hole in zip((n for n in nodes if n.tag == 'Hole'), holes):
        xy = position(node.attrib)
        candidates = pad_index.get(xy, []) if xy is not None else []
        span = hole.get('span') or {}
        endpoint_layers = [span.get('fromLayer'), span.get('toLayer')]
        candidates = [p for p in candidates if p['layer'] in endpoint_layers]
        errors = []
        if not hole['net']:
            errors.append('hole net missing: cannot certify same-net association')
        if not all(endpoint_layers):
            errors.append('hole span missing')
        if not hole['padstack']:
            errors.append('hole padstack missing: cannot certify unique ownership')
        if not candidates:
            errors.append('no same-position endpoint candidates')
        if any(p['transform'] or p['set_transform'] for p in candidates):
            errors.append('transformed candidate requires frame normalization')
        # Candidate inventory is deliberately not a physical acceptance result.
        reconciliation.append(dict(hole_line=lines[node], hole_byte=offsets[node],
            hole=hole, endpoint_layers=endpoint_layers, candidates=candidates,
            errors=errors, status='UNVERIFIED_GEOMETRIC_CONTACT_AND_UNION'))
    # Uniqueness uses explicit padstack references; co-located other stacks
    # remain in the ledger and are never silently merged into that identity.
    ownership = collections.Counter((r['hole']['net'], r['hole']['padstack'],
                                    position(r['hole']))
                                   for r in reconciliation)
    for row in reconciliation:
        hole = row['hole']
        matched = [p for p in row['candidates'] if p['net'] == hole['net']
                   and p['padstack'] == hole['padstack']]
        counts = collections.Counter(p['layer'] for p in matched)
        row['owned_pad_bytes'] = [p['byte'] for p in matched]
        if any(counts[layer] != 1 for layer in row['endpoint_layers']):
            row['errors'].append('endpoint padstack is not one-to-one')
        if ownership[(hole['net'], hole['padstack'], position(hole))] != 1:
            row['errors'].append('padstack location shared by holes')
        row['identity_status'] = 'FAIL' if row['errors'] else 'PASS_IDENTITY_ONLY'
    return dict(endpoint_reconciliation=reconciliation, input_sha256=hashlib.sha256(Path(path).read_bytes()).hexdigest(),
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
                      if k not in {'records', 'cross_layer_holes', 'primitive_without_pinref', 'duplicates', 'issues', 'endpoint_reconciliation'}}))
