# SPDX-License-Identifier: Apache-2.0
"""Small independent CPU TPFA backend and rational reference, SI throughout.

Dense elimination intentionally limits this synthetic harness to small grids.
Production and large-grid benchmarking require accepted adapters.
"""
import math
import time
from fractions import Fraction
from common import cost, identity
from validate import balance, native, case_check


def solve(matrix, rhs, rational=False):
    cast = (lambda x: Fraction(str(x))) if rational else float
    a = [[cast(v) for v in row] + [cast(b)] for row, b in zip(matrix, rhs)]
    n = len(a)
    for k in range(n):
        pivot = max(range(k, n), key=lambda i: abs(a[i][k]))
        a[k], a[pivot] = a[pivot], a[k]
        if not a[k][k]:
            raise ValueError('singular_operator')
        for i in range(k+1, n):
            factor = a[i][k]/a[k][k]
            for j in range(k+1, n+1):
                a[i][j] -= factor*a[k][j]
            a[i][k] = cast(0)
    x = [cast(0)] * n
    for i in reversed(range(n)):
        x[i] = (a[i][n]-sum(a[i][j]*x[j] for j in range(i+1, n)))/a[i][i]
    return [float(v) for v in x]


def assemble(c, representation='diag3'):
    if representation not in ('scalar', 'diag3'):
        raise ValueError('representation')
    case_check(c)
    axes = [c['axes_m'][a] for a in 'xyz']
    nx, ny, nz = [len(a)-1 for a in axes]
    n = nx*ny*nz
    if n > 256:
        raise ValueError('synthetic_dense_limit_256')
    cells = []
    materials = {m['id']: m['k_diag_W_mK'] for m in c['materials']}
    copper = {m['layer']: m['k_diag_W_mK'] for m in c['copper']}
    for j in range(ny):
        for i in range(nx):
            for k in range(nz):
                pos = (i, j, k)
                box = [axes[a][pos[a]] for a in range(3)] + [axes[a][pos[a]+1] for a in range(3)]
                center = [(box[a]+box[a+3])/2 for a in range(3)]
                layer = next(l for l in c['layers'] if l['z'][0] <= center[2] < l['z'][1])
                cells.append(dict(box=box, center=center, width=[box[a+3]-box[a] for a in range(3)],
                                  conductivity=copper.get(layer['id'], materials[layer['material']])))
                if representation == 'scalar':
                    cells[-1]['conductivity'] = [sum(cells[-1]['conductivity'])/3]*3
    matrix = [[0.]*n for _ in range(n)]
    rhs = [0.]*n
    edges, boundaries = [], []
    for j in range(ny):
        for i in range(nx):
            for k in range(nz):
                u = (j*nx+i)*nz+k
                cell = cells[u]
                w = cell['width']
                for axis, neighbour in ((0, u+nz if i+1 < nx else None),
                                        (1, u+nx*nz if j+1 < ny else None),
                                        (2, u+1 if k+1 < nz else None)):
                    if neighbour is None:
                        continue
                    other = cells[neighbour]
                    area = math.prod(w[a] for a in range(3) if a != axis)
                    g = area/(w[axis]/(2*cell['conductivity'][axis]) + other['width'][axis]/(2*other['conductivity'][axis]))
                    matrix[u][u] += g
                    matrix[neighbour][neighbour] += g
                    matrix[u][neighbour] -= g
                    matrix[neighbour][u] -= g
                    edges.append((u, neighbour, g))
                for on, side, temperature in ((k == 0, 'bottom', c['boundary']['bottom_K']),
                                               (k == nz-1, 'top', c['boundary']['ambient_K'])):
                    if not on:
                        continue
                    resistance = w[2]/(2*cell['conductivity'][2])
                    if side == 'top':
                        h = c['boundary']['top_h_W_m2K']
                        if h == 0:
                            continue
                        resistance += 1/h
                    g = w[0]*w[1]/resistance
                    matrix[u][u] += g
                    rhs[u] += g*temperature
                    boundaries.append((u, g, temperature))
    source = [0.]*n
    for obj in c['dies'] + c['spots']:
        b = obj['box']
        volume = math.prod(b[a+3]-b[a] for a in range(3))
        for u, cell in enumerate(cells):
            overlap = math.prod(max(0, min(b[a+3], cell['box'][a+3])-max(b[a], cell['box'][a])) for a in range(3))
            source[u] += obj['power_W']*overlap/volume
    rhs = [b+s for b, s in zip(rhs, source)]
    return matrix, rhs, cells, edges, boundaries, source


def run(c, representation='diag3', prepared=None):
    start = time.perf_counter()
    matrix, rhs, cells, edges, boundaries, source = prepared if prepared is not None else assemble(c, representation)
    setup = time.perf_counter()
    diagonal = [matrix[i][i] for i in range(len(matrix))]
    if any(not math.isfinite(v) or v <= 0 for v in diagonal):
        raise ValueError('invalid_jacobi_diagonal')
    scaled_matrix = [[value/diagonal[i] for value in row] for i, row in enumerate(matrix)]
    scaled_rhs = [value/diagonal[i] for i, value in enumerate(rhs)]
    x = solve(scaled_matrix, scaled_rhs)
    solved = time.perf_counter()
    residual = [math.fsum(a*t for a, t in zip(row, x))-b for row, b in zip(matrix, rhs)]
    out = [0.]*len(x)
    for u, v, g in edges:
        flux = g*(x[u]-x[v])
        out[u] += flux
        out[v] -= flux
    boundary_flux = []
    for u, g, datum in boundaries:
        flux = g*(x[u]-datum)
        out[u] += flux
        boundary_flux.append(flux)
    imbalance = [v-s for v, s in zip(out, source)]
    lateral = dict.fromkeys(('xmin', 'xmax', 'ymin', 'ymax'), 0.)
    check = native(dict(rhs=rhs, x=x, residual=residual, native_exit='converged', rtol=3e-10))
    physical = balance(dict(cell_W=imbalance, global_W=math.fsum(boundary_flux)-math.fsum(source), lateral_W=lateral))
    checks = dict(original_relative=check['original_relative'], max_cell_abs_W=max(map(abs, imbalance)),
                  global_abs_W=math.fsum(boundary_flux)-math.fsum(source), lateral_W=lateral)
    return dict(numerical_status='PASS' if check['status'] == physical['status'] == 'PASS' else 'FAIL',
                checks=checks, temperature_K=x, cells=cells, discretization=identity([c['axes_m'], representation, matrix]),
                operator=matrix, rhs_W=rhs, source_W=source, representation=representation,
                pc='jacobi', preconditioning=dict(method='left_diagonal_scaling', diagonal=diagonal,
                    scaled_diagonal=[scaled_matrix[i][i] for i in range(len(matrix))]),
                native_calls=1, method='synthetic/1', method_version='1',
                cost=cost(start, c, {'operator': setup-start, 'solve': solved-setup, 'recovery': time.perf_counter()-solved}))


def mms(levels):
    # Nonuniform 1D member of a diagonal 3D tensor: u=sin(pi*z), kz=2+z.
    # Exact source -(k u')'; Dirichlet endpoints. Conservative vertex dual cells.
    errors, hs = [], []
    for n in levels:
        z = [(i/n)**1.2 for i in range(n+1)]
        lower, diag, upper, rhs = [], [], [], []
        for i in range(1, n):
            left, right = z[i]-z[i-1], z[i+1]-z[i]
            vol = (left+right)/2
            gl = (2+(z[i-1]+z[i])/2)/left
            gr = (2+(z[i]+z[i+1])/2)/right
            lower.append(-gl)
            upper.append(-gr)
            diag.append(gl+gr)
            rhs.append(((2+z[i])*math.pi**2*math.sin(math.pi*z[i])-math.pi*math.cos(math.pi*z[i]))*vol)
        for i in range(1, n-1):
            f = lower[i]/diag[i-1]
            diag[i] -= f*upper[i-1]
            rhs[i] -= f*rhs[i-1]
        x = [0.]*(n-1)
        for i in reversed(range(n-1)):
            x[i] = (rhs[i]-(upper[i]*x[i+1] if i+1 < n-1 else 0))/diag[i]
        errors.append(math.sqrt(sum((x[i-1]-math.sin(math.pi*z[i]))**2*(z[i+1]-z[i-1])/2 for i in range(1, n))))
        hs.append(max(b-a for a, b in zip(z, z[1:])))
    return dict(levels=levels, temperature_L2=errors, h=hs, tensor='diag3',
                active_gradient_axis='z', transverse_coefficients=[3, 4], variable_coefficients=True, nonuniform_axes=True)
