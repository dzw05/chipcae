# SPDX-License-Identifier: Apache-2.0
"""Physical reference: rational box intersections and LDL transpose factorization.

No tested assembly, indexing or elimination routines are imported here.
"""
from fractions import Fraction as Q
from itertools import product


def reconstruct(case, representation='diag3'):
    axes = [[Q(str(x)) for x in case['axes_m'][a]] for a in 'xyz']
    boxes = []
    tensors = []
    # Explicit canonical coordinates; face adjacency is found geometrically.
    for j, i, k in product(range(len(axes[1])-1), range(len(axes[0])-1), range(len(axes[2])-1)):
        box = [(axes[a][v], axes[a][v+1]) for a, v in enumerate((i, j, k))]
        layer = next(l for l in case['layers'] if Q(str(l['z'][0])) <= sum(box[2])/2 < Q(str(l['z'][1])))
        material = next(m for m in case['materials'] if m['id'] == layer['material'])
        tensor = next((m['k_diag_W_mK'] for m in case['copper'] if m['layer'] == layer['id']), material['k_diag_W_mK'])
        tensor = list(map(lambda x: Q(str(x)), tensor))
        tensors.append([sum(tensor)/3]*3 if representation == 'scalar' else tensor)
        boxes.append(box)
    return box_reference(case, boxes, tensors)


def box_reference(case, boxes, tensors):
    n = len(boxes)
    a = [[Q(0) for _ in boxes] for _ in boxes]
    b = [Q(0) for _ in boxes]
    for u, box in enumerate(boxes):
        widths = [hi-lo for lo, hi in box]
        for v in range(u):
            other = boxes[v]
            for axis in range(3):
                if box[axis][0] != other[axis][1] and box[axis][1] != other[axis][0]:
                    continue
                area = Q(1)
                for d in range(3):
                    if d != axis:
                        area *= max(Q(0), min(box[d][1], other[d][1])-max(box[d][0], other[d][0]))
                g = area/(widths[axis]/(2*tensors[u][axis]) + (other[axis][1]-other[axis][0])/(2*tensors[v][axis]))
                a[u][u] += g
                a[v][v] += g
                a[u][v] -= g
                a[v][u] -= g
        for side, datum in ((0, 'bottom_K'), (1, 'ambient_K')):
            if box[2][side] != Q(str(case['axes_m']['z'][0 if side == 0 else -1])):
                continue
            h = Q(str(case['boundary']['top_h_W_m2K']))
            if side and not h:
                continue
            resistance = widths[2]/(2*tensors[u][2]) + (1/h if side else 0)
            g = widths[0]*widths[1]/resistance
            a[u][u] += g
            b[u] += g*Q(str(case['boundary'][datum]))
        for source in case['dies'] + case['spots']:
            volume, overlap = Q(1), Q(1)
            for d in range(3):
                lo, hi = Q(str(source['box'][d])), Q(str(source['box'][d+3]))
                volume *= hi-lo
                overlap *= max(Q(0), min(hi, box[d][1])-max(lo, box[d][0]))
            b[u] += Q(str(source['power_W']))*overlap/volume
    # Symmetric LDL^T, independent of the tested pivoted Gaussian elimination.
    l = [[Q(i == j) for j in range(n)] for i in range(n)]
    d = [Q(0)]*n
    for i in range(n):
        for j in range(i):
            l[i][j] = (a[i][j]-sum(l[i][k]*d[k]*l[j][k] for k in range(j)))/d[j]
        d[i] = a[i][i]-sum(l[i][k]**2*d[k] for k in range(i))
    y = []
    for i in range(n):
        y.append(b[i]-sum(l[i][j]*y[j] for j in range(i)))
    x = [Q(0)]*n
    for i in reversed(range(n)):
        x[i] = y[i]/d[i]-sum(l[j][i]*x[j] for j in range(i+1, n))
    return dict(operator=[[float(v) for v in row] for row in a], rhs_W=list(map(float, b)), temperature_K=list(map(float, x)))


def reconstruct_mesh(case, mesh):
    """Generate reference partitions directly from the requested physical axes."""
    boxes, tensors = [], []
    x, y, z = [[Q(str(v)) for v in case['axes_m'][a]] for a in 'xyz']
    for bottom, top in zip(z, z[1:]):
        cuts = sorted(set(x + ([(x[0]+x[1])/2] if mesh != 'global_structured' and bottom >= 2 else [])))
        for left, right in zip(cuts, cuts[1:]):
            for front, back in zip(y, y[1:]):
                yc = [front, back]
                if mesh == 'layerwise_local_refinement' and left == x[0] and front == y[0] and bottom >= 2:
                    yc.insert(1, (front+back)/2)
                for a, b in zip(yc, yc[1:]):
                    boxes.append([(left, right), (a, b), (bottom, top)])
                    layer = next(l for l in case['layers'] if l['z'][0] <= (bottom+top)/2 < l['z'][1])
                    material = next(m for m in case['materials'] if m['id'] == layer['material'])
                    values = next((c['k_diag_W_mK'] for c in case['copper'] if c['layer'] == layer['id']), material['k_diag_W_mK'])
                    tensors.append([Q(str(v)) for v in values])
    return box_reference(case, boxes, tensors)
