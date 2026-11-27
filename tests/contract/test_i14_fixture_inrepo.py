"""Mandatory standard-library acceptance tests for the frozen I14 fixture."""

import ast
import hashlib
import importlib
import inspect
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from unittest.mock import patch

# Never leave runtime caches in the strictly frozen fixture file set.
sys.dont_write_bytecode = True

# Literal expectations transcribed from the task brief, not fixture outputs.
MANIFEST = {
    'E_C_not_spd/expected.json': '3b010269377ded2fdbcbfc1ac68daac520e7a1a57de1a3d17d2c2b41cd5764d1',
    'E_C_not_spd/input.txt': '03718d44172646c25524d7e233d6edab30b27533be090ba9a4e38a18510b6296',
    'E_conflicting_prescribed/expected.json': 'b640c8e6893ae2bd4ff429340d741bfdb1025eda520148748699386ce8232a7d',
    'E_conflicting_prescribed/input.txt': '5165d2f6d6b0436387fa15f198195365d69e848cbbbec65e3b5ead60764e6f04',
    'E_duplicate_gid/expected.json': 'e72de3a05ef5513ddf1ce40c97287fd2a9ac390de13bac92394be3eb86c35c25',
    'E_duplicate_gid/input.txt': 'dd90c10eae7d041ee5f08df8fc2a12239847be577254810d7028cc0e4f32fd33',
    'E_embedded_face_metadata/expected.json': '1dd943bde96cd4ed9e30899ea1e913a9d7a2cd19502662693d9ad2304f77c95c',
    'E_embedded_face_metadata/input.txt': '1236c9aa01fe7c1743f6171c01dd24de31ffc2ca2bc7b74af2df1a37b7e57eb3',
    'E_fixed_no_bc/expected.json': 'd495c0e6dcdad7d554152ca311991e174ad139d5575f54d7a17ee53523642ebd',
    'E_fixed_no_bc/input.txt': '930d4e045062d4332261b29ca5ba321b180df3f7f7260178cccf125fb379919b',
    'E_mixed_support/expected.json': '5d68b9a06981fcf78b4fcc11dc56802b9f6e9a873000f24d14da558d49b12f7d',
    'E_mixed_support/input.txt': '94aa6730c283dc83610b9aeaffff702bdc231246130d94789f40e246f5733051',
    'E_not_converged/expected.json': 'db364b16b4a772909d909c1dbb35612dd60fcad37d6666aebe61a9e4c365a51d',
    'E_not_converged/input.txt': '51085d91cc0b3565d69dafda31c3ee401d3c7816c385442030f7df102f27760a',
    'E_preconditioner/expected.json': '4ab1fa1c71726b5d71b7ea8899378461d7a24d5c9a0d69116308ef3fe0f30453',
    'E_preconditioner/input.txt': '1c6de3517add145dc2e6d2300eb48dc90d2e6c0a5367564274ca03026a3215a1',
    'E_unmatched_layer/expected.json': 'ca2a7037b2f5dda55f074d01f5e388c70f2ec5640ef130176f2f12f5597749f5',
    'E_unmatched_layer/input.txt': '6251d8cf0ee52401f28079b818398e7dc6423f52ed760d0eed38a5febe5e4e20',
    'P1_free_iso_rigid/expected.json': 'b35e16fa5e6c263b47a47979107b1abf019ef61877c131d7bfa4af2f30fdcc1d',
    'P1_free_iso_rigid/input.txt': '6f2feb8d12a69e7cca259b37a9a552f79ce9944c97c565aa4d649ad50f442385',
    'P2_free_bilayer_aniso_rigid/expected.json': '70f0b7fce3461799b5b87704dd4d300f6252fc47e4387cf4bcd99477f833c04c',
    'P2_free_bilayer_aniso_rigid/input.txt': '3fe2fb518577d68afa08aa8edb096af7e7ee5e9123da1c9b4910bbd40245ac4b',
    'P3_fixed_bottom_prescribed/expected.json': '07b920532987740026f80230243acd95713e2fe4b67a9d4edf9472a82569b1e5',
    'P3_fixed_bottom_prescribed/input.txt': '51459ce1abd3d212efc9d32b54066d4bf341a40720c413467b524be521fd37dd',
    'P4_bimetal_timoshenko/expected.json': '2af694d377a68142fac7add3b7fb8bbb21346613c2f12e6b7de8fd3f389ef11a',
    'P4_bimetal_timoshenko/input.txt': '044afc81fd3be46fd3292366584efa1b2c267be2026d1ab3ff4988b0b0215828',
    'P5_cut_step_embedded_top/expected.json': '079d8245761f9726101959c7ca35c619ba6cc2bb8eea108cd9432b363d8e7c80',
    'P5_cut_step_embedded_top/input.txt': '2fc92e4bcccbd732319b620bd8c7c0b22ebce6e98531ac74ef47dcf80c56b8a8',
    'cases.json': 'a6ed377c11931382f0595b8aebf7c2a4743ebf12f137abe24693eb5b8f477415',
    'check.py': '972af0df76360b37e5ae47ec5196ca3feb8228a2f7285332953fdb6954702a4b',
    'dump_actual.cpp': 'f3c3d9519271895d63bceb41e4d8b173d8ef1f0a25ec50df2f6d9a551bbc4159',
    'gen.py': 'd5429db03c4452f3b81c0b99cada90da8f22adae328b4e984344626a96402737',
}

OVERRIDE = 'CHIPCAE_FVM_I14_FIXTURE_DIR'
METHOD = 'test_frozen_i14_fourteen_cases_including_embedded_top_and_bad_metadata'
MISSING = 'isolated missing fixture: cases.json'


def isolated_instance(module):
    instance = module.AdapterAcceptance(METHOD)
    instance.contract = None
    instance.contract_missing = MISSING
    return instance


class I14FixtureAcceptance(unittest.TestCase):
    def fixture_present(self):
        self.assertTrue((FIXTURE / 'cases.json').is_file(),
                        f'missing in-repository frozen fixture index: {FIXTURE / "cases.json"}')

    def integration(self):
        with patch.object(sys, 'path', [str(REPOSITORY / 'tests/integration/fvm_case_e2e'),
                                       *sys.path]):
            return importlib.import_module('test_fvm_case_e2e')

    def resolver(self):
        module = self.integration()
        self.assertTrue(callable(getattr(module, 'frozen_i14_fixture', None)),
                        'missing frozen_i14_fixture resolver')
        return module

    def checker(self, directory):
        return subprocess.run([sys.executable, '-B', str(directory / 'check.py')],
                              cwd=directory, env={**os.environ, 'PYTHONDONTWRITEBYTECODE': '1'},
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, timeout=30)

    def assert_missing(self, result, selected):
        path, reason = result
        self.assertIsNone(path)
        self.assertIsInstance(reason, str)
        self.assertTrue(reason)
        self.assertIn(str(selected), reason)
        self.assertIn('cases.json', reason)

    def test_t1_frozen_file_set_hashes_and_executable_bits(self):
        files = {path.relative_to(FIXTURE).as_posix()
                 for path in FIXTURE.rglob('*') if path.is_file()}
        self.assertEqual(files, set(MANIFEST))
        self.assertEqual(len(files), 32)
        for name, digest in MANIFEST.items():
            with self.subTest(file=name):
                self.assertEqual(hashlib.sha256((FIXTURE / name).read_bytes()).hexdigest(), digest)
        for name in ('check.py', 'gen.py'):
            self.assertNotEqual((FIXTURE / name).stat().st_mode & 0o111, 0, name)

    def test_t2_frozen_checker_self_check(self):
        self.fixture_present()
        result = self.checker(FIXTURE)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertTrue(result.stdout.splitlines(), result.stdout)
        self.assertEqual(result.stdout.splitlines()[-1], 'OK (14 cases, self-check)')

    def test_t3_tampered_expected_displacement_fails(self):
        self.fixture_present()
        with tempfile.TemporaryDirectory(prefix='i14-tamper-') as temporary:
            copied = Path(temporary) / 'fixture'
            shutil.copytree(FIXTURE, copied)
            expected = copied / 'P1_free_iso_rigid/expected.json'
            values = json.loads(expected.read_text())
            values['U_cell'][0][0] += 1e-9
            expected.write_text(json.dumps(values))
            result = self.checker(copied)
            self.assertEqual(result.returncode, 1, result.stdout)
            self.assertIn('FAIL P1_free_iso_rigid', result.stdout)

    def test_t4_invalid_overrides_never_fall_back(self):
        module = self.resolver()
        with tempfile.TemporaryDirectory(prefix='i14-override-') as temporary:
            for selected in (Path(temporary), Path(temporary) / 'nonexistent'):
                with self.subTest(directory=selected), patch.dict(os.environ, {OVERRIDE: str(selected)}):
                    self.assert_missing(module.frozen_i14_fixture(), selected)

    def test_t4_default_is_in_repository(self):
        module = self.resolver()
        with patch.dict(os.environ):
            os.environ.pop(OVERRIDE, None)
            self.assertEqual(module.frozen_i14_fixture(), (FIXTURE, None))

    def test_t4_valid_override_takes_precedence(self):
        module = self.resolver()
        with tempfile.TemporaryDirectory(prefix='i14-valid-override-') as temporary:
            selected = Path(temporary)
            (selected / 'cases.json').write_text('{}')
            with patch.dict(os.environ, {OVERRIDE: str(selected)}):
                self.assertEqual(module.frozen_i14_fixture(), (selected, None))

    def test_t4_index_directory_is_missing(self):
        module = self.resolver()
        with tempfile.TemporaryDirectory(prefix='i14-index-directory-') as temporary:
            selected = Path(temporary)
            (selected / 'cases.json').mkdir()
            with patch.dict(os.environ, {OVERRIDE: str(selected)}):
                self.assert_missing(module.frozen_i14_fixture(), selected)

    def test_t4_missing_default_has_diagnostic(self):
        module = self.resolver()
        with tempfile.TemporaryDirectory(prefix='i14-default-') as temporary:
            with patch.dict(os.environ), patch.object(module, 'SOURCE', Path(temporary)):
                os.environ.pop(OVERRIDE, None)
                self.assert_missing(module.frozen_i14_fixture(),
                                    Path(temporary) / 'tests/contract/fixtures/fvm-elastic-api-1.0')

    def test_t4_missing_fixture_is_failure_without_class_setup(self):
        result = unittest.TestResult()
        isolated_instance(self.integration()).run(result)
        self.assertEqual(result.testsRun, 1)
        self.assertEqual(len(result.failures), 1, repr(result.__dict__))
        self.assertEqual(len(result.errors), 0, repr(result.errors))
        self.assertEqual(len(result.skipped), 0, repr(result.skipped))
        self.assertFalse(result.wasSuccessful())
        self.assertIn('frozen I14 fixture missing: ' + MISSING, result.failures[0][1])

    def test_t4_resolver_and_failure_are_wired(self):
        adapter = self.integration().AdapterAcceptance
        self.assertNotIn('skipTest', inspect.getsource(getattr(adapter, METHOD)))
        setup = textwrap.dedent(inspect.getsource(adapter.setUpClass))
        self.assertIn('frozen_i14_fixture(', setup)
        tree = ast.parse(setup)
        assigned = {node.attr for statement in ast.walk(tree) if isinstance(statement, ast.Assign)
                    for target in statement.targets for node in ast.walk(target)
                    if isinstance(node, ast.Attribute) and isinstance(node.value, ast.Name)
                    and node.value.id == 'cls'}
        self.assertTrue({'contract', 'contract_missing'} <= assigned, assigned)

    def test_t5_missing_fixture_child_exits_one(self):
        code = """
import sys
import unittest
sys.dont_write_bytecode = True
sys.path.insert(0, sys.argv[1])
import test_fvm_case_e2e as module
instance = module.AdapterAcceptance(sys.argv[2])
instance.contract = None
instance.contract_missing = sys.argv[3]
result = unittest.TestResult()
instance.run(result)
print('testsRun=%d failures=%d errors=%d skipped=%d' %
      (result.testsRun, len(result.failures), len(result.errors), len(result.skipped)))
raise SystemExit(0 if result.wasSuccessful() else 1)
"""
        with tempfile.TemporaryDirectory(prefix='i14-child-') as temporary:
            result = subprocess.run(
                [sys.executable, '-B', '-S', '-c', code,
                 str(REPOSITORY / 'tests/integration/fvm_case_e2e'), METHOD, MISSING],
                cwd=temporary, env={**os.environ, 'PYTHONDONTWRITEBYTECODE': '1'},
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=30)
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn('testsRun=1 failures=1 errors=0 skipped=0', result.stdout)


if __name__ == '__main__':
    REPOSITORY = Path(sys.argv[1]).resolve()
    FIXTURE = REPOSITORY / 'tests/contract/fixtures/fvm-elastic-api-1.0'
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(I14FixtureAcceptance)
    raise SystemExit(0 if unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful() else 1)
