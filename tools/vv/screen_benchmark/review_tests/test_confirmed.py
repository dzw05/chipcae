# SPDX-License-Identifier: Apache-2.0
"""Regressions for the confirmed review, without changing frozen acceptance tests."""
import copy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'src'))
from common import fixture
from numerical import run
from replay import SyntheticBackend, reference, compare, execute
from benchmark import request
from experiments import mesh_run, thermal_experiment


class ConfirmedReview(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.output = Path(self.tmp.name) / 'temporary'
        self.output.mkdir()
        self.env = patch.dict(os.environ, SCREEN_VV_OUTPUT=str(Path(self.tmp.name) / 'durable'))
        self.env.start()
        self.addCleanup(self.env.stop)
        self.case = fixture('synthetic.json')

    def test_all_meshes_execute_distinct_discretizations(self):
        results = request('mesh_experiments', dict(supported=['global_structured', 'layerwise_structured', 'layerwise_local_refinement']), self.output)
        self.assertEqual(len({r['cell_count'] for r in results.values()}), 3)
        for r in results.values():
            self.assertEqual(r['status'], 'PASS')
            self.assertEqual(r['native_calls'], 1)
            self.assertLessEqual(r['errors']['max_temperature_K'], 1e-5)
            self.assertGreater(r['cost']['wall_s'], 0)

    def test_four_thermal_inputs_and_actual_layered_solution(self):
        results = [thermal_experiment(dict(kind=k)) for k in ('layered_1d', 'interlayer_oblique_gradient', 'local_source', 'local_refinement')]
        self.assertEqual(len({json.dumps(r['physical_input'], sort_keys=True) for r in results}), 4)
        self.assertLessEqual(results[0]['errors']['analytic_center_K'], 1e-6)
        self.assertEqual(results[-1]['mesh'], 'layerwise_local_refinement')
        for r in results:
            self.assertEqual(r['status'], 'PASS')

    def test_reference_detects_operator_rhs_and_index_mutations(self):
        good = run(self.case)
        for target in ('operator', 'rhs_W', 'temperature_K'):
            bad = copy.deepcopy(good)
            if target == 'operator':
                bad[target][0][0] += 1
            else:
                bad[target][0] += 1
            self.assertEqual(reference(bad, self.case)['status'], 'FAIL')
        with patch('replay.assemble', side_effect=AssertionError('tested assembler called')), patch('replay.solve', side_effect=AssertionError('tested solver called')):
            self.assertEqual(reference(good, self.case)['status'], 'PASS')

    def test_scalar_uses_isotropic_conductivity_and_full_sequence(self):
        self.case['materials'][0]['k_diag_W_mK'] = [2, 4, 9]
        scalar = run(self.case, 'scalar')
        diagonal = run(self.case, 'diag3')
        self.assertNotEqual(scalar['operator'], diagonal['operator'])
        for representation in ('scalar', 'diag3'):
            result = compare(dict(case=self.case, representation=representation), self.output)
            self.assertGreaterEqual(len(result['versions']), 20)
            self.assertGreater(len({r['incremental']['discretization'] for r in result['versions']}), 1)
            for r in result['versions']:
                self.assertTrue(r['same_discretization'])
                self.assertLessEqual(r['difference_K'], 1e-5)
                self.assertEqual(r['incremental']['status'], 'PASS')

    def test_material_copper_and_boundary_updates_do_not_retain_physics(self):
        backend = SyntheticBackend()
        backend.execute(backend.prepare(self.case), {})
        for kind in ('material', 'copper', 'boundary'):
            c = copy.deepcopy(self.case)
            if kind == 'material':
                c['materials'][0]['k_diag_W_mK'][2] = 13
            elif kind == 'copper':
                c['copper'] = [dict(layer='top', k_diag_W_mK=[4, 3, 19])]
            else:
                c['boundary']['ambient_K'] = 309
            r = backend.execute(backend.prepare(c), {})
            full = run(c)
            self.assertEqual(r['cells'], full['cells'])
            self.assertLessEqual(max(abs(a-b) for a, b in zip(r['temperature_K'], full['temperature_K'])), 1e-5)

    def test_history_has_one_solve_per_new_version(self):
        import replay
        original = SyntheticBackend.execute
        calls = []
        def observed(backend, context, p):
            calls.append(context['case'])
            return original(backend, context, p)
        with patch.object(SyntheticBackend, 'execute', observed):
            r = request('replay_scenarios', dict(seed=1218, scenarios=['branch_from_middle', 'undo_redo', 'reopen']), self.output)
        self.assertEqual(len(calls), 21)  # 20 originals and one new branch.
        self.assertEqual(r['scenarios']['undo_redo']['additional_native_calls'], 0)
        self.assertEqual(r['scenarios']['reopen']['additional_native_calls'], 0)

    def test_failed_request_is_durable_and_repeat_does_not_solve(self):
        failed = run(self.case)
        failed['numerical_status'] = 'FAIL'
        p = dict(case=self.case, request_id='bad')
        with patch('replay.run', return_value=failed):
            first = execute(p, self.output)
        self.assertEqual(first['status'], 'FAIL')
        self.assertGreater(first['cost']['failure_s'], 0)
        with patch('replay.run', side_effect=AssertionError('repeat solved')):
            self.assertEqual(execute(p, self.output)['additional_native_calls'], 0)

    def test_cli_empty_and_representation_selection(self):
        manifest = Path(self.tmp.name) / 'manifest.json'
        manifest.write_text(json.dumps(dict(versions=[])))
        def cli(target):
            return subprocess.run([sys.executable, '-B', str(ROOT/'src/replay.py'), '--manifest', str(manifest), '--backend', 'synthetic/1', '--mode', 'incremental', '--output', str(target)], capture_output=True)
        empty = Path(self.tmp.name) / 'empty'
        self.assertEqual(cli(empty).returncode, 1)
        self.assertEqual(json.loads((empty/'replay.json').read_text())['status'], 'FAIL')
        self.case['materials'][0]['k_diag_W_mK'] = [2, 3, 7]
        manifest.write_text(json.dumps(dict(versions=[dict(id='s', representation='scalar', physical_input=self.case)])))
        target = Path(self.tmp.name) / 'scalar'
        self.assertEqual(cli(target).returncode, 0)
        r = json.loads((target/'replay.json').read_text())['results'][0]
        self.assertEqual(r['operator'], run(self.case, 'scalar')['operator'])

    def test_cli_numerical_failure_retains_evidence(self):
        import replay
        manifest = Path(self.tmp.name) / 'failure.json'
        manifest.write_text(json.dumps(dict(versions=[dict(id='bad', physical_input=self.case)])))
        r = run(self.case)
        r['temperature_K'][0] += 1
        argv = ['replay', '--manifest', str(manifest), '--backend', 'synthetic/1',
                '--mode', 'incremental', '--output', str(self.output)]
        with patch.object(sys, 'argv', argv), patch('replay.run', return_value=r):
            with self.assertRaises(SystemExit) as caught:
                replay.main()
        self.assertEqual(caught.exception.code, 1)
        result = json.loads((self.output/'replay.json').read_text())
        self.assertEqual(result['status'], 'FAIL')
        self.assertGreater(result['cost']['failure_s'], 0)
        self.assertGreater(result['results'][0]['max_difference_from_rebuild_K'], 1e-5)

    def test_single_cell_retains_both_boundary_datums(self):
        c = self.case
        c['axes_m']['z'] = [0, 4]
        c['boundary']['ambient_K'] = 319
        backend = SyntheticBackend()
        r = backend.execute(backend.prepare(c), {})
        self.assertEqual(reference(r, c)['status'], 'PASS')

    def test_duplicate_copper_and_evidence_schema_mutations(self):
        self.case['copper'] = [dict(layer='top', k_diag_W_mK=[1, 2, 3])]*2
        self.assertEqual(request('validate_case', self.case, self.output)['status'], 'REJECTED')
        for schema in (None, 'screen-benchmark-evidence/2'):
            e = fixture('valid_evidence.json')
            if schema is None:
                del e['schema']
            else:
                e['schema'] = schema
            r = request('validate_evidence', dict(case=fixture('evidence_problem.json'), evidence=e), self.output)
            self.assertIn('evidence_schema', r['diagnostics'])

    def test_empty_spots_and_changed_material_probe(self):
        self.case['spots'] = []
        r = request('local_source', dict(case=self.case, inspect=['invented']), self.output)
        self.assertNotIn('status', r)
        self.assertNotIn('invented', r['inspected'])
        self.assertTrue(r['spot_exterior_support'])
        old = copy.deepcopy(self.case)
        self.case['materials'][0]['k_diag_W_mK'] = [3]*3
        r = request('local_source', dict(case=self.case, old_case=old), self.output)
        self.assertFalse(r['old_probe']['same_material_side'])

    def test_audit_survives_temp_cleanup_with_costs_and_gap_owners(self):
        request('thermal_experiment', dict(kind='local_source'), self.output)
        request('execute', dict(case=self.case, request_id='audit'), self.output)
        self.case['copper'] = [dict(layer='missing', k_diag_W_mK=[1]*3)]
        request('validate_case', self.case, self.output)
        import shutil
        shutil.rmtree(self.output)
        records = [json.loads(line) for line in (Path(os.environ['SCREEN_VV_OUTPUT'])/'experiment-measurements.jsonl').read_text().splitlines()]
        self.assertEqual(len(records), 3)
        self.assertGreater(records[-1]['measured_cost']['failure_s'], 0)
        self.assertGreater(records[0]['result']['cost']['wall_s'], 0)
        self.assertTrue(all(g['owner'] and g['status'] == 'UNVERIFIED' for g in records[0]['missing']))


if __name__ == '__main__':
    unittest.main(verbosity=2)
