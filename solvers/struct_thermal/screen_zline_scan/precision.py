"""Check attainability for binary64 rises. No solver output is read.

Let z approximate A^-1 b and W be a row-scaled integer second difference
along the strong axis. Any candidate x in the same binades satisfies
    distance(W z, lattice) <= ||W A^-1|| (||b-Ax|| + ||b-Az||).
We certify both the binades and a norm upper bound using vertical paths.
NumPy floating point operations only propose witnesses. All bounds use
integers and rational arithmetic on the independent TPFA coefficients.
"""
from fractions import Fraction as F
from math import gcd, isqrt

import numpy as np

from check import ROOT, equation, inputs

S = 1 << 120


def exact(value):
    n, d = value.as_integer_ratio()
    if S % d:
        raise ValueError("increase fixed-point precision")
    return n * (S // d)


def upper_norm(values):
    return isqrt(sum(int(x)**2 for x in values)) + 1


def product(a, b):
    # Never allow wraparound in a certificate.
    if (int(abs(a.astype(object)).max()) * int(abs(b.astype(object)).max())
            * a.shape[1] >= 2**62):
        raise OverflowError("matrix product")
    return a @ b


def bound_norm(y):
    # Round Y down to P/Q. For G=P P^T and any integer L,
    # lambda_max(G) <= t + ||t I - G - L L^T||_F.
    m, n = y.shape
    q = 1 << 24
    rounded = y // (S // q)
    if abs(rounded).max() > 2*q:
        raise ValueError("unexpected adjoint magnitude")
    p = rounded.astype(np.int64)
    gram = product(p, p.T)
    t = int(np.linalg.eigvalsh(gram)[-1]) + q
    if not 0 < t < 2**61:
        raise ValueError("invalid spectral estimate")
    complement = t*np.eye(m, dtype=np.int64) - gram
    factor = np.rint(np.linalg.cholesky(complement)).astype(np.int64)
    error = upper_norm((complement - product(factor, factor.T)).flat)
    return F(isqrt(t+error)+1 + isqrt(m*n)+1, q)


def apply(rows, v):
    # Sparse integer matrix times one or many column vectors.
    return np.array([sum(a*v[j] for j, a in row.items()) for row in rows], dtype=object)


def witness(a, rows, b, steps):
    inv = np.linalg.inv(a)
    z = np.zeros_like(b, dtype=object)
    defect = b*S
    for _ in range(steps):
        step = inv @ defect.astype(float) / float(S)
        z += np.frompyfunc(int, 1, 1)(step)
        defect = b*S - apply(rows, z)
    return z, F(upper_norm(defect.flat), S*S)


def strong_rows(layout, edges):
    # Inverse centre spacings, proportional to x conductance on each
    # high-k line. Common factors give the quantum in each row.
    weights = ([1]*8 if layout == "uniform" else [30, 20, 15, 15, 15, 15, 12, 10])
    result = []
    for j in range(7):
        for k in (3, 4, 5, 9, 10, 11):
            first = 12*j+k
            unit = edges[first] // weights[0]
            for i in range(9):
                q = first+84*i
                l = weights[i-1] if i else 0
                r = weights[i] if i < 8 else 0
                row = {q: unit*(l+r)}
                if l:
                    row[q-84] = -unit*l
                if r:
                    row[q+84] = -unit*r
                result.append((row, unit*gcd(l, r)))
    return result


def certify(doc, case):
    rhs, faces = equation(doc, case, .03)
    n = len(rhs)
    rows = [{i: 0} for i in range(n)]
    edges = {}
    vertical = []
    for i, j, value in faces:
        g = exact(value)
        rows[i][i] += g
        if j >= 0:
            rows[j][j] += g
            rows[i][j] = rows[j][i] = -g
        if j == i+84:
            edges[i] = g
        if j == i+1 or (j < 0 and i % 12 == 0):
            vertical.append(g)
    # Cauchy-Schwarz along 12-edge paths from the grounded bottom gives
    # ||v||^2 <= 144/min(g_z) * v^T A v for every vector v.
    if len(vertical) != n or min(vertical) <= 0:
        raise ValueError("vertical path")
    inverse = F(144*S, min(vertical))
    b = np.array(list(map(exact, rhs)), dtype=object)
    bnorm = F(upper_norm(b), S)
    a = np.zeros((n, n))
    for i, row in enumerate(rows):
        for j, g in row.items():
            a[i, j] = g/S
    z, defect = witness(a, rows, b, 5)
    # For any candidate with relative residual below one part in 10^8,
    # bound the distance to z, hence the spacing of all used entries.
    radius = inverse*(defect + bnorm/10**8)
    w = np.zeros((n, 378), dtype=object)
    squared = 0
    for col, (row, scale) in enumerate(strong_rows(case["layout"], edges)):
        lower = min(z[i] for i in row)/F(S) - radius
        if lower <= 0:
            raise ValueError("nonpositive binade")
        # Choose the largest power of two <= lower. Larger binades
        # still lie on this lattice, including across a binade boundary.
        exponent = lower.numerator.bit_length()-lower.denominator.bit_length()
        if F(2)**exponent > lower:
            exponent -= 1
        quantum = scale * (S >> (52-exponent))
        for i, g in row.items():
            w[i, col] = g
        rem = sum(g*z[i] for i, g in row.items()) % quantum
        squared += min(rem, quantum-rem)**2
    distance = F(isqrt(squared), S*S)
    y, error = witness(a, rows, w, 2)
    op = bound_norm(y.T) + inverse*error
    floor = min(F(1, 10**8), (distance/op - defect)/bnorm)

    # Cover binary64 flux evaluation too. At most 2 face operations
    # and 6 additions per row. Bound the absolute edge sums at z, and
    # use ||A_abs|| <= 2 max diagonal on x-z. For R=||b-Ax||,
    # ||computed residual|| >= (1-u*C)R - u*(B+flux+C*defect).
    # u covers the accumulated rounding and the final norm reduction.
    flux = [0]*n
    for i, j, value in faces:
        f = exact(value)*abs(z[i]-(z[j] if j >= 0 else 0))
        flux[i] += f
        if j >= 0:
            flux[j] += f
    absolute = F(upper_norm(flux), S*S)
    c = 2*max(row[i] for i, row in enumerate(rows))*inverse/S
    u = F(16, 2**53)
    if u*c >= 1:
        raise ValueError("rounding bound")
    evaluated = ((1-u*c)*floor - u*(bnorm+absolute+c*defect)/bnorm
                 - F(1, 2**900)) * (1-F(4096, 2**53))
    print(case["id"], "||b|| upper", float(bnorm), "primal defect", float(defect),
          "adjoint defect", float(error), "||WA^-1|| upper", float(op),
          "distance lower", float(distance), "real floor", float(floor),
          "binary64 floor", float(evaluated), "above gate", evaluated > F(3, 10**10))


if __name__ == "__main__":
    config = inputs(ROOT / "fixtures")
    for item in config["cases"]:
        if item["id"].endswith("-a1000-j10000-t1"):
            certify(config, item)
