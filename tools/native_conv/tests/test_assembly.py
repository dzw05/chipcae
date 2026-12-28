"""Synthetic assembly only; independent axis/material/cell golden values."""
import copy
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / 'native_conv.py'
MAPPED = '''chipcae.mapped-problem/1 diag3
2 1 2
10 12 14
20 24
30 31 32
2
1 2 3
4 5 6
0 1 1 0
2
0 1 0 1
'''


def assembly():
    bodies = []
    for role, lo, hi, volume, k in [
        ('silicon', [1, 1, 3], [3, 3, 4], 4, 100),
        ('tim', [1, 1, 4], [3, 3, 4.5], 2, 5),
        ('lid', [0, 0, 4.5], [4, 4, 5], 8, 200),
        ('adhesive', [0, 0, 2], [.5, .5, 3], .25, 2),
    ]:
        bodies.append(dict(id=role, role=role, lo_m=lo, hi_m=hi,
                           volume_m3=volume, k_W_mK=k))
    return dict(schema='chipcae.synthetic-assembly/1', profile='synthetic',
                units='m', placement_m=[10, 20, 30], bodies=bodies)


class AssemblyTests(unittest.TestCase):
    def run_conv(self, a=None, mapped=MAPPED):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        (root/'mapped.txt').write_text(mapped)
        (root/'conditions.json').write_text(json.dumps({
            'schema': 'chipcae.thermal-conditions/1', 'profile': 'synthetic'}))
        (root/'assembly.json').write_text(json.dumps(assembly() if a is None else a))
        p = subprocess.run([sys.executable, str(SCRIPT), '--mapped', str(root/'mapped.txt'),
            '--conditions', str(root/'conditions.json'), '--assembly', str(root/'assembly.json'),
            '--out', str(root/'partial.tokens')], capture_output=True, text=True)
        return p, root

    def success(self, a=None, mapped=MAPPED):
        p, root = self.run_conv(a, mapped)
        self.assertEqual(p.returncode, 0, p.stderr)
        return json.loads((root/'mapping-report.json').read_text()), (root/'partial.tokens').read_text()

    def assert_numbers(self, actual, expected):
        self.assertEqual(len(actual), len(expected))
        for a, e in zip(actual, expected):
            self.assertAlmostEqual(a, e, delta=1e-10 + 5.5e-6 * abs(e))

    def test_assembly_interface_insertion_exact_and_single_placement(self):
        r, _ = self.success()
        f = r['fields']
        self.assertEqual([f[n]['value'] for n in ('nx', 'ny', 'nz')], [5, 4, 6])
        for axis, expected in [('x', [10, 10.5, 11, 12, 13, 14]),
                               ('y', [20, 20.5, 21, 23, 24]),
                               ('z', [30, 31, 32, 33, 34, 34.5, 35])]:
            self.assert_numbers([f[f'{axis}[{i}]']['value'] for i in range(len(expected))], expected)
        # A nearby interface must remain distinct, even within the C++ near() tolerance.
        a = assembly()
        a['bodies'][3].update(hi_m=[1-1e-12, .5, 3], volume_m3=(1-1e-12)*.5)
        near, _ = self.success(a)
        self.assertEqual(near['fields']['nx']['value'], 5)
        self.assertLess(near['fields']['x[1]']['value'], 11)
        self.assert_numbers([near['fields']['x[2]']['value']], [11])

    def test_assembly_merges_ulp_near_duplicate_translated_edge(self):
        # body + placement lands 2 ULP below board node x=12: merge onto 12, never move the board.
        gap = 2 * math.ulp(12.0)
        a = assembly()
        a['bodies'][3].update(hi_m=[2 - gap, .5, 3], volume_m3=(2 - gap) * .5)
        self.assertNotEqual(2 - gap + 10, 12.0)
        r, tokens = self.success(a)
        exact = assembly()
        exact['bodies'][3].update(hi_m=[2, .5, 3], volume_m3=1.0)
        e, etokens = self.success(exact)
        f = r['fields']
        xs = [f[f'x[{i}]']['value'] for i in range(f['nx']['value'] + 1)]
        self.assertEqual(xs, [e['fields'][f'x[{i}]']['value'] for i in range(e['fields']['nx']['value'] + 1)])
        self.assertIn(12.0, xs)
        self.assertNotIn(2 - gap + 10, xs)
        self.assertEqual(tokens, etokens)
        self.assertEqual(r['assembly']['near_duplicate_merges'],
                         [dict(axis='x', body='adhesive', side='hi', before=2 - gap + 10, after=12.0)])
        self.assertEqual(e['assembly']['near_duplicate_merges'], [])

    def test_assembly_append_body_materials_then_air_zero_based(self):
        r, _ = self.success()
        f = r['fields']
        self.assertEqual(f['Nm']['value'], 7)
        for i, expected in enumerate([[1, 2, 3], [4, 5, 6], [100]*3, [5]*3,
                                      [200]*3, [2]*3, [.02551]*3]):
            self.assert_numbers([f[f'materials[{i}].k{d}']['value'] for d in 'xyz'], expected)
        self.assertEqual(r['assembly']['body_material_ids'],
                         {'silicon': 2, 'tim': 3, 'lid': 4, 'adhesive': 5})
        self.assertEqual(r['assembly']['air_material_id'], 6)
        # scalar PCB remains scalar: appended isotropic triples need no invented promotion.
        scalar, _ = self.success(mapped=MAPPED.replace('diag3', 'scalar')
                                 .replace('1 2 3', '1 1 1').replace('4 5 6', '4 4 4'))
        self.assertEqual(scalar['fields']['kind']['value'], 'scalar')

    def test_assembly_rebuild_all_cells_and_direction_k_fastest(self):
        r, tokens = self.success()
        # Hand-written columns, each six z-cells; x outermost, y next.
        expected = [int(t) for t in '''
            0 1 5 6 6 4   0 1 6 6 6 4   0 1 6 6 6 4   0 1 6 6 6 4
            0 1 6 6 6 4   0 1 6 6 6 4   0 1 6 6 6 4   0 1 6 6 6 4
            0 1 6 6 6 4   0 1 6 6 6 4   0 1 6 2 3 4   0 1 6 6 6 4
            1 0 6 6 6 4   1 0 6 6 6 4   1 0 6 2 3 4   1 0 6 6 6 4
            1 0 6 6 6 4   1 0 6 6 6 4   1 0 6 6 6 4   1 0 6 6 6 4
        '''.split()]
        f = r['fields']
        self.assertEqual([f[f'material[{i}]']['value'] for i in range(120)], expected)
        flags = [0, 1, 0, 0, 0, 0] * 20
        self.assertEqual([f[f'direction[{i}]']['value'] for i in range(120)], flags)
        self.assertEqual(f['warning']['value'], 20)
        suffix = [str(v) for v in expected + [20] + flags]
        self.assertEqual(tokens.split()[-241:], suffix)
        self.assertEqual(len(tokens.split()), 285)
        self.assertFalse(r['consumable_native'])
        self.assertIsNone(f['bottom_K']['value'])
        self.assertEqual(r['grid_stage'], 'synthetic-assembled')
        self.assertTrue(r['assembly_read'])
        self.assertEqual(len(r['inputs']), 3)
        self.assertEqual(f['material[12]']['source']['field'], 'material[0]')
        self.assertEqual(f['direction[12]']['source']['field'], 'direction[0]')

    def test_assembly_rejects_non_synthetic_and_invalid_geometry(self):
        bad_inputs = []
        for key, value in [('schema', 'chipcae.rb1-assembly/1'), ('profile', 'rb1_first_run'),
                           ('units', 'mm'), ('source_board', {'path': 'never-open'})]:
            a = assembly()
            a[key] = value
            bad_inputs.append(a)
        for key, value in [('volume_m3', 3), ('k_W_mK', 0), ('lo_m', [1, 1, 0])]:
            a = assembly()
            a['bodies'][0][key] = value
            bad_inputs.append(a)
        a = assembly()
        a['bodies'][1]['id'] = 'silicon'
        bad_inputs.append(a)
        a = assembly()
        a['bodies'][2]['hi_m'][0] = 3
        a['bodies'][2]['volume_m3'] = 6
        bad_inputs.append(a)
        for a in bad_inputs:
            with self.subTest(a=a):
                p, root = self.run_conv(copy.deepcopy(a))
                self.assertEqual(p.returncode, 2, p.stderr)
                self.assertFalse((root/'partial.tokens').exists())
                self.assertFalse((root/'mapping-report.json').exists())


if __name__ == '__main__':
    unittest.main()
