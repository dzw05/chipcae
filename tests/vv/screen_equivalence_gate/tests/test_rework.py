"""Additive regressions for physical failure precedence and retained geometry."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
LEAF = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(LEAF/'src'))
from score import compare_pair
from reference import solve_reference

class Rework(unittest.TestCase):
    def test_directionality_preserves_failure(self):
        for angle in (-45, 45):
            for value, status in ((1e-9, 'FAIL'), (0., 'UNVERIFIED')):
                result = compare_pair(dict(check='global_abs', value=value, unit='W', representation='diag3', angle_deg=angle))
                self.assertEqual(result['status'], status)
                self.assertEqual(result['directionality'], 'unexpressed')

    def test_adiabatic_directionality(self):
        for angle in (-45, 45):
            for values, status in ((dict(xmin=0., xmax=0., ymin=0., ymax=0.), 'UNVERIFIED'),
                                   (dict(xmin=1e-9, xmax=-1e-9, ymin=0., ymax=0.), 'FAIL'),
                                   (dict(xmin=0., xmax=0., ymin=0.), 'UNVERIFIED')):
                with self.subTest(angle=angle, values=values):
                    result = compare_pair(dict(check='adiabatic_sides', values=values,
                                               representation='diag3', angle_deg=angle))
                    self.assertEqual(result['status'], status)
                    self.assertEqual(result['directionality'], 'unexpressed')
                    self.assertFalse(result['eligible'])

    def test_cli_preserves_conflict(self):
        vectors = json.loads((LEAF/'fixtures/acceptance.json').read_text())
        request = next(v['request'] for v in vectors if v['name']=='conflict_retains_both_sources')
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            (root/'input.json').write_text(json.dumps(request))
            p=subprocess.run([sys.executable, str(LEAF/'src/driver.py'), 'score', '--evidence', str(root/'input.json'), '--out', str(root/'result.json')], capture_output=True)
            result=json.loads((root/'result.json').read_text())
            self.assertEqual(p.returncode, 2)
            self.assertEqual(result['status'], 'CONFLICT')
            self.assertEqual(result['sources'], [request['conflict']['clause'], request['conflict']['code']])
            self.assertFalse(result['lock']['dispatch'])

    def test_island_present_at_every_resolution_and_window(self):
        vectors=json.loads((LEAF/'fixtures/acceptance.json').read_text())
        for gradient in 'XY':
            request=next(v['request'] for v in vectors if v['name']=='reference_island_'+gradient)
            result=solve_reference(request)
            for record in result['records']:
                self.assertGreater(record['copper_cells'], 0)
                self.assertAlmostEqual(record['copper_area'], 2., places=10)
            self.assertEqual(result['stability'], 'UNVERIFIED')
