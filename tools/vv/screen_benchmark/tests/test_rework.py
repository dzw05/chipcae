"""Regression checks for durable branches and interactive comparison coverage."""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'src'))
from common import fixture, identity, strict_load
from experiments import scenarios
from replay import compare


def test_branch_first_response_is_durable(tmp_path):
    result = scenarios(dict(seed=1218, scenarios=['branch_from_middle']), tmp_path)
    branch = result['scenarios']['branch_from_middle']['versions'][0]
    assert branch['id'] == 'branch'
    assert branch['first_response_frozen'] is True
    frozen = strict_load((tmp_path / 'frozen/branch.json').read_text())
    assert identity(frozen) == branch['frozen_response_identity']
    assert 'reference_authorization' not in frozen
    assert branch['status'] == 'PASS'


def test_comparison_covers_interactive_versions(tmp_path):
    result = compare(dict(case=fixture('synthetic.json'), representation='diag3'), tmp_path)
    assert [r['edit'] for r in result['versions']] == (
        ['initial'] + ['power'] * 7 + ['source_move'] * 5 + ['cooling'] * 3 + ['joint'] * 4)


# unittest adapters keep these same pytest functions in the formal CTest path.
import tempfile
import unittest

class Rework(unittest.TestCase):
    def test_branch_first_response_is_durable(self):
        with tempfile.TemporaryDirectory() as tmp:
            test_branch_first_response_is_durable(Path(tmp))

    def test_comparison_covers_interactive_versions(self):
        with tempfile.TemporaryDirectory() as tmp:
            test_comparison_covers_interactive_versions(Path(tmp))

    def test_jacobi_execution_all_modes(self):
        import json
        import subprocess
        import tempfile
        from unittest.mock import patch
        import numerical
        import replay
        from generate import generate
        for mode in ('cold', 'rebuild', 'incremental'):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                manifest = generate(dict(seed=1218, suite='interactive'), root/'gen')
                version = manifest['versions'][0]
                (root/'manifest.json').write_text(json.dumps(dict(manifest, versions=[version])))
                command = [sys.executable, str(Path(replay.__file__)), '--manifest', str(root/'manifest.json'),
                           '--backend', 'synthetic/1', '--mode', mode, '--output', str(root/'out')]
                subprocess.run(command, check=True, capture_output=True)
                result = strict_load((root/'out/replay.json').read_text())['results'][0]
                self.assertEqual(result['pc'], 'jacobi')
                self.assertEqual(result['preconditioning']['method'], 'left_diagonal_scaling')
                self.assertTrue(all(abs(v-1.) < 1e-12 for v in result['preconditioning']['scaled_diagonal']))
