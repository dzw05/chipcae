"""CLI tests: catch reordered tokens, fabricated physics and lost provenance."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / 'native_conv.py'
MAPPED = '''chipcae.mapped-problem/1
diag3
2 1 2
0 .1 .3
0 .2
0 .4 .9
2
1 2 3
4 5 6
0 1 1 0
2
0 1 0 1
'''

class ConverterTests(unittest.TestCase):
    def run_conv(self, mapped=MAPPED, conditions=None, assembly=False):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        (root/'mapped.txt').write_text(mapped)
        (root/'conditions.json').write_text(json.dumps(conditions or {
            'schema': 'chipcae.thermal-conditions/1', 'profile': 'synthetic',
            'boundaries': [{'kind':'adiabatic'}]*5 + [
                {'kind':'convective', 'ambient_K':298.15, 'h_W_m2K':25}],
            'surface_sources':[{'id':'not-a-die', 'watts':30}]}))
        cmd = [sys.executable, str(SCRIPT), '--mapped', str(root/'mapped.txt'),
               '--conditions', str(root/'conditions.json'), '--out', str(root/'partial.tokens')]
        if assembly:
            cmd += ['--assembly', str(root/'must-not-be-opened.json')]
        p = subprocess.run(cmd, capture_output=True, text=True)
        return p, root

    def test_order_and_provenance(self):
        p, root = self.run_conv()
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual((root/'partial.tokens').read_text(),
            '2 1 2 0 .1 .3 0 .2 0 .4 .9 diag3 2 1 2 3 4 5 6 0 1 1 0 2 0 1 0 1')
        r = json.loads((root/'mapping-report.json').read_text())
        self.assertFalse(r['consumable_native'])
        self.assertEqual(r['fields']['material[2]']['source']['line'], 10)
        self.assertEqual(r['fields']['material[2]']['source']['field'], 'material[2]')
        self.assertEqual(r['fields']['ambient_K']['value'], 298.15)
        self.assertEqual(r['fields']['h']['source']['field'], '$.boundaries[5].h_W_m2K')
        self.assertIsNone(r['fields']['bottom_K']['value'])
        self.assertIn('surface_sources', [x['field'] for x in r['pending']])
        self.assertTrue(all(x['status']=='PENDING-§6' for x in r['pending']))

    def test_fixture_prefix_bytes(self):
        fixture = (Path(__file__).resolve().parents[3] / 'solvers' / 'struct_thermal' /
                   'tests' / 'fixtures' / 'native-three-cell.input.native').read_bytes()
        self.assertEqual(len(fixture), 111)
        self.assertEqual(hashlib.sha256(fixture).hexdigest(),
                         'b4d1cbc0fded0f471d89b45de61d6de202108b916871b1e69056c343d4108613')
        mapped = 'chipcae.mapped-problem/1 scalar 3 1 1 0 1 2 3 0 1 0 1 1 1 1 1 0 0 0 0 0 0 0'
        p, root = self.run_conv(mapped)
        self.assertEqual(p.returncode, 0, p.stderr)
        prefix = (root/'partial.tokens').read_bytes()
        self.assertEqual(prefix, b'3 1 1 0 1 2 3 0 1 0 1 scalar 1 1 1 1 0 0 0 0 0 0 0')
        self.assertTrue(fixture.startswith(prefix + b' '))

    def test_rb1_does_not_invent_or_read_assembly(self):
        p, root = self.run_conv(conditions={'schema':'chipcae.thermal-conditions/1',
            'profile':'rb1_first_run', 'assembly':{'path':'never-read','sha256':'unknown'}}, assembly=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        r = json.loads((root/'mapping-report.json').read_text())
        self.assertIsNone(r['fields']['ambient_K']['value'])
        self.assertIsNone(r['fields']['h']['value'])
        self.assertEqual(r['grid_stage'], 'mapped-only; assembly NOT applied')

    def test_invalid_mapped_rejected_without_output(self):
        for bad in [MAPPED.replace('2\n0 1 0 1','1\n0 1 0 1'),
                    MAPPED.replace('0 1 0 1','0 2 0 0'),
                    MAPPED.replace('0 .1 .3','0 .1 .1'),
                    MAPPED.replace('1 2 3','NaN 2 3'),
                    MAPPED.replace('0 1 1 0','0 2 1 0'),
                    MAPPED+' 30', MAPPED.replace('diag3','scalar')]:
            with self.subTest(bad=bad):
                p, root = self.run_conv(bad)
                self.assertNotEqual(p.returncode, 0)
                self.assertFalse((root/'partial.tokens').exists())

    def test_unknown_boundary_position_is_missing(self):
        p, root = self.run_conv(conditions={'schema':'chipcae.thermal-conditions/1',
            'profile':'synthetic','boundaries':[{'kind':'convective','ambient_K':300,'h_W_m2K':20}]})
        self.assertEqual(p.returncode, 0, p.stderr)
        r = json.loads((root/'mapping-report.json').read_text())
        self.assertIsNone(r['fields']['h']['value'])

if __name__ == '__main__':
    unittest.main()
