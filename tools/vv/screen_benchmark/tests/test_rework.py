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
