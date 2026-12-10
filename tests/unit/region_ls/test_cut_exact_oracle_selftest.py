"""Hand-derived checks for the independent oracle; including the compiled accumulator.

For standalone runs, set CHIPCAE_EXACT_ACCUM_DUMP or put cut_exact_oracle_dump on PATH.
"""
from contextlib import redirect_stdout
from io import StringIO
import json
import math
import os
import subprocess
import sys
import tempfile
from pathlib import Path
import time
import unittest
from unittest.mock import patch
from fractions import Fraction as F

import cut_exact_oracle as oracle
import cut_exact_oracle_compare as compare
import cut_union_actual as union_actual
from cut_exact_oracle_cases import cases, validate_case


class ExactOracleTests(unittest.TestCase):
    def test_cpp_accumulator_arithmetic(self):
        data = json.loads(subprocess.check_output(
            [os.environ.get('CHIPCAE_EXACT_ACCUM_DUMP', 'cut_exact_oracle_dump'),
             '--accum-selftest'], text=True))
        def pair(value):
            self.assertEqual(len(value), 2)
            self.assertTrue(all(math.isfinite(x) for x in value))
            return sum((F.from_float(float(x)) for x in value), F(0))
        expected = dict(two_product_subnormal=F(2)**-1074,
                        subnormal_sum=F(2)**-1073,
                        subnormal_product_recovery=F(2)**-1074,
                        product_residual_recovery=F(2)**-103,
                        cross_residual_recovery=F(2)**-52+F(2)**-104,
                        low_low_residual_recovery=F(2)**-105,
                        overflow_recovery=F.from_float(sys.float_info.max),
                        cancellation=F(1), zeros=F(0))
        for name, want in expected.items():
            with self.subTest(name=name):
                self.assertEqual(pair(data[name]), want)
        # A two-word result cannot keep all three widely separated terms;
        # finite output is required here; the graph below checks error bounds.
        self.assertTrue(all(math.isfinite(x) for x in data['mixed']))
        self.assertLessEqual(abs(pair(data['underflow_output'])-F(2)**-1075), F(2)**-1075)
        self.assertLessEqual(abs(pair(data['subnormal_rounding'])-
                                 (F(2)**-1022+F(2)**-1076)), F(2)**-1074)
        self.assertTrue(any(not math.isfinite(x) for x in data['nonfinite']))
        cube = [F(1), F(1, 2), F(1, 2), F(1, 2), F(5, 16), F(1, 4),
                F(1, 4), F(5, 16), F(1, 4), F(5, 16)]
        tetra = [F(1), F(1, 8), F(1, 8), F(1, 8), F(1, 16), F(0),
                 F(0), F(1, 16), F(0), F(1, 16)]
        for prefix, values in [('cube', cube), ('tetra', tetra)]:
            for i, want in enumerate(values):
                with self.subTest(moment=prefix+str(i)):
                    self.assertEqual(pair(data[prefix+str(i)]), want)
        for i, (a, b, c) in enumerate(oracle.MOMENTS):
            self.assertEqual(pair(data['separated'+str(i)]),
                             (F(1)+F(2)**-80)/2**(a+2*b+3*c))

    def test_cpp_accumulator_forward_bounds(self):
        data = json.loads(subprocess.check_output(
            [os.environ.get('CHIPCAE_EXACT_ACCUM_DUMP', 'cut_exact_oracle_dump'),
             '--accum-selftest'], text=True))
        u, eta = F(2)**-53, F(2)**-1074
        gamma2 = 2*u/(1-2*u)
        # Knuth TwoSum (TAOCP 4.2.2), FMA TwoProduct (Ogita/Rump/Oishi
        # 2005, Algorithm 3.5), and Higham's gamma_k rounding model.
        # This bounds the implemented double-word operations, not Sum2/Dot2.
        # In mantissa units |hi| <= 1, |lo| <= u. Alignment of the smaller
        # pair contributes <= eta in total. Each TwoSum is error-free.
        # Bound the magnitudes of s.hi/s.lo/t.hi/t.lo/u.hi/u.lo/v.lo in
        # order; each scalar rounding uses |fl(x)-x| <= u|x| + eta/2.
        H, L = 2+eta/2, 2*u+eta/2
        sh, sl = (1+u)*H+eta/2, u*H+eta/2
        th, tl = (1+u)*L+eta/2, u*L+eta/2
        uh, ul = (1+u)*(sl+th)+eta/2, u*(sl+th)+eta/2
        vl = u*(sh+uh)+eta/2
        # Two rounded low additions, alignment, and normalization. The last
        # can scale down by at most four, contributing <= 2*eta.
        add_mantissa = gamma2*(vl+ul+tl) + eta/(1-2*u) + 3*eta
        # Four exact scaled TwoProducts, summed with at most three additions.
        # All partial products have magnitude < 2, hence exponent <= 2.
        # Each addition contributes <= 2^2 * add_mantissa in these units.
        mul_mantissa = 3*4*add_mantissa
        def raw(row):
            hi, lo, exponent = row
            self.assertTrue(all(math.isfinite(x) for x in (hi, lo)))
            self.assertLessEqual(abs(F.from_float(lo)), u)
            if hi:
                self.assertGreaterEqual(abs(hi), .5)
                self.assertLess(abs(hi), 1)
            return (F.from_float(hi)+F.from_float(lo))*F(2)**exponent
        exact, error_bound, inexact = F(0), F(0), 0
        for i, (a, b, product, previous, result) in enumerate(data['graph']):
            with self.subTest(node=i):
                A, B, P, S, R = map(raw, (a, b, product, previous, result))
                product_bound = mul_mantissa*F(2)**(a[2]+b[2])
                addition_bound = add_mantissa*F(2)**max(product[2], previous[2])
                self.assertLessEqual(abs(P-A*B), product_bound)
                self.assertLessEqual(abs(R-S-P), addition_bound)
                exact += A*B
                error_bound += product_bound+addition_bound
                self.assertLessEqual(abs(R-exact), error_bound)
                inexact += R != exact
        self.assertGreater(inexact, 0, 'graph must exercise rounded arithmetic')

    def pair_dump(self):
        # Exercise the private schema using an existing case's binary64 axes.
        # Geometry and quadrature accuracy are checked by the compiled oracle groups.
        case = cases('levels')[0]
        axes = [[case['box'][d]+(case['box'][d+2]-case['box'][d])*i/count
                 for i in range(count+1)]
                for d, count in enumerate((case['nx'], case['ny']))]
        z, endpoint = [0.0], 0.0
        for thickness in case['layers']:
            z.extend(endpoint+thickness*i/case['n_elem_min']
                     for i in range(1, case['n_elem_min']+1))
            endpoint += thickness
        record = dict(gid=0, poly_vol=[.25, 0], volfrac=[.5, 0], vq_w_sum=[.5, 0],
                      mom={''.join(map(str, p)): [.25, 0] for p in oracle.MOMENTS},
                      mom_mfem={''.join(map(str, p)): [.25, 0] for p in oracle.MOMENTS},
                      sq=[[side, 0, [0, 0], [0, 0], [0, 0], [0, 0]]
                          for side in (0, 1, 2, 3, 4, 5, -1)],
                      ext=[0, 0, 0], eb=[], bq_n=[])
        return dict(snap_phi=case['snap_phi'], quad_degree=case['quad_degree'],
                    axes=[*axes, z], kept=[[0, 0, 0, 0]], cut=[record]), case

    def read_pair_dump(self, data, case, fem=False):
        # Use the real JSON parser: its Fraction decimals differ from the exact
        # rational identities of the binary64 components they round-trip to.
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/'pairs.json'
            path.write_text(json.dumps(data), encoding='utf-8')
            return compare.validate_dump(compare.read_json(path), case, fem)

    def accumulated_fields(self, record):
        fields = [(record, key) for key in ('poly_vol', 'volfrac', 'vq_w_sum')]
        for name in ('mom', 'mom_mfem'):
            fields.extend((record[name], key) for key in record[name])
        for group in record['sq']:
            fields.extend((group, index) for index in range(2, 6))
        return fields

    def test_pair_dump_normalizes_every_accumulated_field(self):
        # Losing lo or retaining its decimal approximation breaks exact consumers.
        expected = F.from_float(.1)+F(1, 2**60)
        for fem in (False, True):
            with self.subTest(fem=fem):
                data, case = self.pair_dump()
                record = data['cut'][0]
                for parent, key in self.accumulated_fields(record):
                    parent[key] = [.1, 2**-60]
                for group in record['sq']:
                    group[1] = 1
                axes, kept, by_cell, cut = self.read_pair_dump(data, case, fem)
                normalized = cut[0]
                for name in ('poly_vol', 'volfrac', 'vq_w_sum'):
                    self.assertIs(type(normalized[name]), F)
                    self.assertEqual(normalized[name], expected)
                for name in ('mom', 'mom_mfem') if fem else ('mom',):
                    for value in normalized[name].values():
                        self.assertIs(type(value), F)
                        self.assertEqual(value, expected)
                for side, group in zip((0, 1, 2, 3, 4, 5, -1), normalized['sq']):
                    self.assertIs(type(group[0]), int)
                    self.assertIs(type(group[1]), int)
                    self.assertEqual(group[:2], [side, 1])
                    for value in group[2:]:
                        self.assertIs(type(value), F)
                        self.assertEqual(value, expected)
                self.assertEqual(axes, tuple(tuple(F(x) for x in a) for a in data['axes']))
                self.assertEqual(kept, {0: (0, 0, 0)})
                self.assertEqual(by_cell, {(0, 0, 0): 0})
                self.assertEqual(normalized['ext'], [0, 0, 0])
                self.assertEqual(normalized['eb'], [])
                self.assertEqual(normalized['bq_n'], [])

    def test_pair_dump_retains_low_component_without_binary64_collapse(self):
        examples = [([1.25, .03125], F(41, 32)),
                    ([1, 2**-54], F(1)+F(1, 2**54)),
                    ([1, -2**-54], F(1)-F(1, 2**54)),
                    ([-1, 2**-54], -F(1)+F(1, 2**54)),
                    ([.1, 2**-60], F(3602879701896397, 2**55)+F(1, 2**60)),
                    ([0, 2**-1074], F(1, 2**1074)),
                    ([1, 2**-1074], F(1)+F(1, 2**1074))]
        for pair, expected in examples:
            with self.subTest(pair=pair):
                data, case = self.pair_dump()
                data['cut'][0]['poly_vol'] = pair
                actual = self.read_pair_dump(data, case)[3][0]['poly_vol']
                self.assertEqual(actual, expected)

    def test_pair_dump_signed_zeros_and_cancellation_are_exact_zero(self):
        pairs = [[hi, lo] for hi in (0.0, -0.0) for lo in (0.0, -0.0)]
        pairs += [[1, -1], [-1, 1], [sys.float_info.max, -sys.float_info.max],
                  [2**-1074, -2**-1074]]
        for pair in pairs:
            with self.subTest(pair=pair):
                data, case = self.pair_dump()
                for parent, key in self.accumulated_fields(data['cut'][0]):
                    parent[key] = pair
                normalized = self.read_pair_dump(data, case, fem=True)[3][0]
                for parent, key in self.accumulated_fields(normalized):
                    self.assertIs(type(parent[key]), F)
                    self.assertEqual(parent[key], F(0))

    def test_pair_dump_rejects_malformed_pairs_in_every_accumulated_field(self):
        malformed = [None, 1, True, False, [], [1], [1, 0, 0], [True, 0], [0, False],
                     [[1], 0], [1, [0]], ['1', 0], [0, {}]]
        data, _ = self.pair_dump()
        for index in range(len(self.accumulated_fields(data['cut'][0]))):
            for pair in malformed:
                with self.subTest(field=index, pair=pair):
                    data, case = self.pair_dump()
                    parent, key = self.accumulated_fields(data['cut'][0])[index]
                    parent[key] = pair
                    with self.assertRaises(AssertionError):
                        self.read_pair_dump(data, case, fem=True)

    def test_pair_dump_rejects_nonfinite_and_binary64_overflow_components(self):
        # 1e309 is a finite Fraction at parse time but cannot represent a double.
        data, _ = self.pair_dump()
        for index in range(len(self.accumulated_fields(data['cut'][0]))):
            for component in (0, 1):
                for token in ('NaN', 'Infinity', '-Infinity', '1e309', '-1e309'):
                    with self.subTest(field=index, component=component, token=token):
                        data, case = self.pair_dump()
                        parent, key = self.accumulated_fields(data['cut'][0])[index]
                        parent[key] = [0, 0]
                        parent[key][component] = 'component'
                        content = json.dumps(data).replace('"component"', token)
                        with tempfile.TemporaryDirectory() as directory:
                            path = Path(directory)/'nonfinite.json'
                            path.write_text(content, encoding='utf-8')
                            with self.assertRaises(AssertionError):
                                compare.validate_dump(compare.read_json(path), case, True)

    def test_pair_dump_empty_surface_group_rejects_each_nonzero_sum(self):
        for side in range(7):
            for index in range(2, 6):
                with self.subTest(side=side, index=index):
                    data, case = self.pair_dump()
                    # Even the smallest nonzero binary64 low part is not empty.
                    data['cut'][0]['sq'][side][index] = [0, 2**-1074]
                    with self.assertRaisesRegex(AssertionError, 'empty sq group has nonzero sums'):
                        self.read_pair_dump(data, case)

    def test_union_process_failure_survives_resource_limit(self):
        # The child exit status must survive even when the wall budget is exceeded.
        for codes in ((23,), (0, 24)):
            with self.subTest(codes=codes), tempfile.TemporaryDirectory() as directory:
                args = ['cut_union_actual', '--dump', 'dump', '--checker', 'check.py',
                        '--out', str(Path(directory)/'actual.json')]
                results = [union_actual.subprocess.CompletedProcess([], code) for code in codes]
                with patch.object(sys, 'argv', args), \
                        patch.object(union_actual.subprocess, 'run', side_effect=results), \
                        patch.object(union_actual.time, 'monotonic', side_effect=[0, 31]), \
                        redirect_stdout(StringIO()):
                    self.assertEqual(union_actual.main(), codes[-1])

    def test_intersection_scales_and_near_parallel_amplification(self):
        ring = [(F(-1), F(-1)), (F(3, 2), F(-1)), (F(-1), F(3, 2))]
        planes = list(oracle._planes(tuple(ring)))
        vertices = oracle.clip_bounds(F(0), F(1), F(0), F(1), planes, ring, F(0))
        v, scale, fixed, tag = next(v for v in vertices if v[0] == (F(1, 2), F(0)))
        # On y=0: S_phi=35/4, |N_x|=5/2, Delta=1, rho=7*gamma_23.
        u = F(1, 2**53)
        gamma23 = 23*u/(1-23*u)
        self.assertEqual(scale, (F(7, 2)/(1-7*gamma23)+F(3, 2), F(0)))
        self.assertEqual(fixed, (False, True))
        self.assertEqual(tag, ('L', 1))
        scales = []
        for epsilon in (F(1, 1000), F(1, 1000000)):
            ring = [(F(-1), F(1, 2)-3*epsilon/2),
                    (F(2), F(1, 2)+3*epsilon/2), (F(2), F(2)), (F(-1), F(2))]
            vertices = oracle.clip_bounds(F(0), F(1), F(1, 2), F(3, 2),
                                          list(oracle._planes(tuple(ring))), ring, F(0))
            scales.append(next(v[1][0] for v in vertices if v[0] == (F(1, 2), F(1, 2))))
        self.assertGreater(scales[1], 900*scales[0])
        self.assertLess(scales[1], 1100*scales[0])

    def test_interval_centroid_rejects_outside_and_accepts_attained_range(self):
        pts = [(F(0), F(0), F(0)), (F(1), F(0), F(0)), (F(0), F(1), F(0))]
        tol = F(1, 1000)
        check = lambda boxes, actual: oracle.centroid_check(
            'polygon_xy', pts, [(1, 0)], boxes, 0, actual, tol)
        self.assertEqual(check([(F(1), F(1))], F(1, 3)), 'pass')
        self.assertEqual(check([(F(1), F(1))], F(1, 3)+2*tol), 'fail')
        # x-centroid=x_vertex/3: [1/3,2/3] is attained continuously.
        self.assertEqual(check([(F(1), F(2))], F(1, 2)), 'pass')
        self.assertEqual(check([(F(1), F(2))], F(2, 3)+2*tol), 'fail')
        # Independent top and bottom endpoint variables make a trapezoid.
        side = [(F(0), F(0), F(0)), (F(0), F(1), F(0)),
                (F(0), F(1), F(1)), (F(0), F(0), F(1))]
        self.assertEqual(oracle.centroid_check('side_sz', side, [(2, 1)],
                         [(F(1), F(2))], 2, F(5, 9), F(0)), 'pass')
        # Trapezoid x-centroid=(x*x+x+1)/(3*(x+1)) has an interior
        # minimum 1/3 at x=0. The root box's corner range misses it.
        quad = [(F(0), F(0), F(0)), (F(1), F(0), F(0)),
                (F(1, 4), F(1), F(0)), (F(0), F(1), F(0))]
        verdict, _, splits = oracle._centroid_result('polygon_xy', quad, [(2, 0)],
                    [(F(-1, 2), F(1, 2))], 0, F(1, 3), F(0))
        self.assertEqual(verdict, 'pass')
        self.assertGreater(splits, 0)

    def test_surface_rule_defects_and_forward_bound(self):
        defects = oracle.rule_defects(6)
        self.assertEqual(len(oracle.triangle_rule_replica(6)), 16)
        self.assertLessEqual(defects['d1'], F(1, 10**15))
        self.assertLessEqual(defects['d2'], F(1, 10**15))
        self.assertGreater(defects['W2'], F(99, 100))
        self.assertLess(defects['W2'], F(101, 100))
        pts = [(F(0), F(0), F(0)), (F(1), F(0), F(0)), (F(0), F(1), F(0))]
        bound = oracle.face_integration_bound({'vertices': pts}, [(F(0),)*3]*3,
                    (4, 0), (F(1),)*3, (F(1),)*3, 16)
        self.assertGreater(bound, F(0))
        self.assertLess(bound, F(1, 10**13))
        with self.assertRaises(AssertionError):
            oracle.face_integration_bound({'vertices': pts}, [(F(1),)*3]*3,
                    (4, 0), (F(1),)*3, (F(1),)*3, 16)

    def test_bound_interfaces_reject_malformed_inputs(self):
        ring = [(F(0), F(0)), (F(1), F(0)), (F(0), F(1))]
        planes = list(oracle._planes(tuple(ring)))
        for bad in [planes[:-1], [tuple(v+1 for v in p) for p in planes]]:
            with self.assertRaises(AssertionError):
                oracle.clip_bounds(F(0), F(1), F(0), F(1), bad, ring, F(0))
        pts = [(*p, F(0)) for p in ring]
        for idxs, boxes in [([(1, 0), (1, 0)], [(F(1), F(2))]*2),
                            ([(3, 0)], [(F(0), F(1))]),
                            ([(1, 0)], [(F(2), F(3))])]:
            with self.assertRaises(AssertionError):
                oracle.centroid_check('polygon_xy', pts, idxs, boxes, 0, F(1, 3), F(0))
        # Side references require separate lower/upper endpoint pairs. Reject
        # other vertex counts even when checking the fixed normal coordinate.
        for side in [[(F(0), F(0), F(0)), (F(0), F(1), F(0)), (F(0), F(0), F(1))],
                     [(F(0), F(0), F(0)), (F(0), F(1), F(0)), (F(0), F(1), F(1, 2)),
                      (F(0), F(1), F(1)), (F(0), F(0), F(1))]]:
            with self.assertRaises(AssertionError):
                oracle.centroid_check('side_sz', side, [], [], 0, F(0), F(0))
        for value in [F(0), F(1, 100), F(2), F(10**-20)]:
            lo, hi = oracle._sqrt_bounds(value)
            self.assertLessEqual(lo*lo, value)
            self.assertGreaterEqual(hi*hi, value)

    def test_snap_margin_includes_plane_roundoff(self):
        # Exact on-plane x=1e6 lies outside the ambiguous open band, but
        # gamma_23*(|x|+|anchor|) is larger than snap: it is not certifiable.
        ring = [(F(10**6), F(0)), (F(10**6+1), F(0)),
                (F(10**6+1), F(1)), (F(10**6), F(1))]
        with self.assertRaisesRegex(AssertionError, 'uncertain snap decision'):
            oracle.check_ambiguity([[F(10**6), F(10**6+1)], [F(0), F(1)],
                                    [F(0), F(1)]], ring, F(1, 10**14))

    def test_clipped_square_moments(self):
        p = oracle.clip_halfplane([(F(0), F(0)), (F(1), F(0)),
                                  (F(1), F(1)), (F(0), F(1))], F(1), F(1), F(1))
        for powers, expected in [((0, 0), F(1, 2)), ((1, 0), F(1, 6)),
                                 ((0, 1), F(1, 6)), ((2, 0), F(1, 12))]:
            self.assertEqual(oracle.poly_monomial(p, *powers), expected)

    def test_triangle_closed_forms_through_degree_four(self):
        # Right triangles: x=u+sx*r, y=v+sy*s, r+s<=1.
        # Integrating s first and the resulting beta integral gives
        # integral(r^a*s^b)=a!*b!/(a+b+2)! independently of barycentric expansion.
        for u, v, sx, sy in [(0, 0, 1, 1), (2, 3, 1, 1), (0, 0, 3, 7)]:
            triangle = [(F(u), F(v)), (F(u+sx), F(v)), (F(u), F(v+sy))]
            for i in range(5):
                for j in range(5-i):
                    expected = sum((F(math.comb(i, a)*math.comb(j, b)
                                      * u**(i-a)*v**(j-b)*sx**a*sy**b
                                      * math.factorial(a)*math.factorial(b),
                                      math.factorial(a+b+2))
                                    for a in range(i+1) for b in range(j+1)), F(0))*sx*sy
                    with self.subTest(triangle=triangle, powers=(i, j)):
                        self.assertEqual(oracle.tri_monomial(triangle, i, j), expected)

    def test_snap_and_ambiguity_nonunit_normals(self):
        snap = F(1, 10**14)
        for n2, norm in [(F(1), F(1)), (F(25), F(5))]:
            for ratio, snapped, ambiguous in [(F(1, 2), True, False),
                                               (F(1), True, True), (F(2), False, False)]:
                for sign in [-1, 1]:
                    f = sign*ratio*snap*norm
                    self.assertEqual(oracle.snap_phi(f, n2, snap), F(0) if snapped else f)
                    self.assertEqual(oracle.ambiguous(f, n2, snap), ambiguous)

    def test_ambiguity_guard_rejects_unit_cell(self):
        snap = F(1, 10**14)
        axes = [[F(0), F(1)]]*3
        for ring in [[(snap, 0), (1, 0), (1, 1), (snap, 1)],
                     [(-3, 9*snap/4), (3*snap, -3*snap/4), (4, 4), (-3, 4)]]:
            with self.assertRaisesRegex(AssertionError, '^ambiguous snap case$'):
                oracle.check_ambiguity(axes, ring, snap)

    def test_concave_ring_rejected(self):
        with self.assertRaisesRegex(ValueError, 'convex'):
            oracle.cell_truth([[F(0), F(1)]]*3,
                              [(0, 0), (1, 0), (F(1, 2), F(1, 2)), (1, 1), (0, 1)],
                              (0, 0, 0), snap=None)

    def test_generated_vertex_ambiguity(self):
        snap = F(1, 10**14)
        axes = [[F(0), F(2)], [F(0), F(3, 2)], [F(0), F(1)]]
        ring = [(0, -1), (1, snap), (1, 2), (0, 2)]
        # Every ORIGINAL corner is unambiguous. The first plane creates
        # (1/(1+snap),0), within the forbidden band of the next plane x=1.
        for a, b, c in oracle._planes(oracle._ring_key(ring)):
            for x in axes[0]:
                for y in axes[1]:
                    self.assertFalse(oracle.ambiguous(a*x+b*y-c, a*a+b*b, snap))
        with self.assertRaisesRegex(AssertionError, '^ambiguous snap case$'):
            oracle.check_ambiguity(axes, ring, snap)

    def test_snapped_cap_keeps_edge_ownership(self):
        offset = F(1, 100)
        truth = oracle.cell_truth([[F(0), F(1)]]*3,
                                  [(0, 0), (1+offset, 0), (0, 1+offset)],
                                  (0, 0, 0), snap=F(1, 10))
        self.assertEqual(truth['cls'], 'cut')
        self.assertEqual(truth['volume'], F(1, 2))
        self.assertEqual(truth['aperture'], [1, 0, 1, 0, F(1, 2), F(1, 2)])
        self.assertEqual(len(truth['eb']), 1)
        self.assertEqual(truth['eb'][0][1], (F(1, 2), F(1, 2), F(1, 2)))
        self.assertEqual(truth['centroid'], (F(1, 3), F(1, 3), F(1, 2)))
        tilted = oracle.cell_truth([[F(0), F(1)]]*3,
                                   [(0, 0), (1+offset, 0), (0, 1)],
                                   (0, 0, 0), snap=F(1, 10))
        # Retained cap endpoints (1,0),(0,1) define the area vector.
        # The original tilted plane's unit normal has unequal x/y components.
        self.assertEqual(tilted['ext'], (F(-1), F(-1), F(0)))

    def test_binary64_input_and_decimal_output_conversion(self):
        self.assertNotEqual(F(.1), F('0.1'))
        truth = oracle.cell_truth([[.1, .4], [0., 1.], [0., 1.]],
                                  [(0., 0.), (.2, 0.), (.2, 1.), (0., 1.)],
                                  (0, 0, 0), snap=None)
        self.assertEqual(truth['volume'], F(.2)-F(.1))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/'precise.json'
            path.write_text('{"sum":0.100000000000000000001}', encoding='utf-8')
            self.assertEqual(compare.read_json(path)['sum'], F('0.100000000000000000001'))
            for content in ['{"sum":NaN}', '{"sum":Infinity}', '{"sum":1,"sum":2}']:
                path.write_text(content, encoding='utf-8')
                with self.assertRaises(AssertionError):
                    compare.read_json(path)

    def test_thin_trapezoid_centroid_independent_antiderivative(self):
        # E3-like sliver: height e*(1-2*x). The factor e cancels from
        # (integral x*(1-2*x) dx)/(integral (1-2*x) dx).
        lo, hi, top, epsilon = F(3, 8), F(5, 12), F(1, 4), F(1, 10**12)
        area = (hi-hi*hi)-(lo-lo*lo)
        first = (hi*hi/2-2*hi**3/3)-(lo*lo/2-2*lo**3/3)
        truth = oracle.cell_truth([[lo, hi], [F(0), top], [F(0), F(1)]],
                                  [(0, top-epsilon), (1, top+epsilon), (1, 1), (0, 1)],
                                  (0, 0, 0), snap=None)
        self.assertEqual(truth['volume'], epsilon*area)
        self.assertEqual(truth['centroid'][0], first/area)
        self.assertEqual(truth['face_centroid'][5][0], first/area)

    def test_case_coverage_and_annotations(self):
        for group, count in [('levels', 8), ('variants', 16), ('aniso', 3), ('fem', 6)]:
            values = cases(group)
            self.assertEqual(len(values), count)
            self.assertEqual(len({v['name'] for v in values}), count)
            for value in values:
                validate_case(value)
        wrong = cases('variants')[0]
        wrong['truth_mode'] = 'nosnap'
        with self.assertRaises(AssertionError):
            validate_case(wrong)

    def test_f_snap_is_unambiguous_and_detectable_on_coarse_grid(self):
        case = next(c for c in cases('variants') if c['family'] == 'F_snap' and c['nx'] == 24)
        axes = [[.875, 22/24], [0., .025], [0., .025]]
        oracle.check_ambiguity(axes, case['ring'], F(case['snap_phi']))
        snapped = oracle.cell_truth(axes, case['ring'], (0, 0, 0), snap=F(case['snap_phi']))
        exact = oracle.cell_truth(axes, case['ring'], (0, 0, 0), snap=None)
        self.assertGreater(compare.snap_difference(snapped, exact), F(1, 10**13))

    def test_ring_canonicalization_and_degeneracy(self):
        ring = [(0, 0), (1, 0), (0, 1)]
        expected = oracle.cell_truth([[0, 1]]*3, ring, (0, 0, 0), snap=None)
        for rotated in [ring[1:]+ring[:1], list(reversed(ring)), ring+[ring[0]]]:
            self.assertEqual(oracle.cell_truth([[0, 1]]*3, rotated, (0, 0, 0), snap=None), expected)
        for bad in [[(0, 0), (1, 1), (2, 2)], [(0, 0), (1, 0), (1, 0), (0, 1)]]:
            with self.assertRaises(ValueError):
                oracle.cell_truth([[0, 1]]*3, bad, (0, 0, 0), snap=None)

    def test_zero_weight_records_and_missing_normals_fail(self):
        axes = [[F(0), F(1)]]*3
        truth = oracle.cell_truth(axes, [(0, 0), (1, 0), (0, 1)], (0, 0, 0), snap=None)
        normal = truth['eb'][0][2]
        record = dict(poly_vol=F(1, 2), volfrac=F(1, 2), vq_w_sum=F(1, 2),
                      mom={''.join(map(str, p)): v for p, v in truth['mom'].items()},
                      ext=truth['ext'], sq=[], eb=[], bq_n=[normal])
        for side, area in enumerate(truth['aperture']):
            centroid = truth['face_centroid'][side] if area else (0, 0, 0)
            record['sq'].append([side, int(area > 0), area, *(area*x for x in centroid)])
        record['sq'].append([-1, 1, truth['eb'][0][0], 0, 0, 0])
        record['eb'] = [[*p, *normal] for p in [(1, 0, 0), (0, 1, 0), (0, 1, 1)]]
        errors = compare.Errors()
        compare.compare_cell(errors, 'analytic_triangle', 0, (0, 0, 0), axes, record, truth, False, [(0, 0), (1, 0), (0, 1)], None)
        self.assertFalse(errors.failures)
        record['sq'][1][1] = 1  # No area, but one raw zero-weight record: forbidden.
        with self.assertRaisesRegex(AssertionError, 'zero aperture n_rec=1'):
            compare.compare_cell(compare.Errors(), 'zero_record', 0, (0, 0, 0),
                                 axes, record, truth, False, [(0, 0), (1, 0), (0, 1)], None)
        record['sq'][1][1] = 0
        record['bq_n'] = []
        with self.assertRaisesRegex(AssertionError, 'missing bq_n expected normal coverage'):
            compare.compare_cell(compare.Errors(), 'missing_normal', 0, (0, 0, 0),
                                 axes, record, truth, False, [(0, 0), (1, 0), (0, 1)], None)


if __name__ == '__main__':
    start = time.monotonic()
    result = unittest.TextTestRunner(verbosity=2).run(
        unittest.defaultTestLoader.loadTestsFromTestCase(ExactOracleTests))
    # Import after the tests so a missing resource module is a failure, never a skip.
    import resource
    rss = max(resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,
              resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss)
    rss /= 1024**2 if sys.platform == 'darwin' else 1024
    wall = time.monotonic()-start
    print(f'MEASURE wall_s={wall:.6f} rss_mib={rss:.3f}')
    assert wall <= 10 and rss <= 128, 'selftest resource limit'
    sys.exit(0 if result.wasSuccessful() else 1)
