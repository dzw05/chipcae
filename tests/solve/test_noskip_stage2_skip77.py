"""Stage 2 acceptance: unavailable dependencies fail instead of becoming skipped tests.

Run isolated interpreters so installed packages cannot conceal missing-dependency paths.
Only the early MPI rank rejection invokes a test executable; no fixture is changed.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch


IMPORT_RUNNER = r'''
import importlib.abc
import runpy
import sys
import types

missing, script, *arguments = sys.argv[1:]
class Missing(importlib.abc.MetaPathFinder):
    def find_spec(self, fullname, path=None, target=None):
        if fullname.split('.')[0] == missing:
            raise ModuleNotFoundError('injected missing ' + missing, name=missing)
sys.meta_path.insert(0, Missing())
# Only imports preceding the intended failure need stand-ins. They never run
# numerical/schema operations; this also avoids transitive imports of the target.
for name in ('numpy', 'h5py', 'jsonschema', 'referencing'):
    if name != missing:
        module = types.ModuleType(name)
        for attribute in ('Draft202012Validator', 'Registry', 'Resource'):
            setattr(module, attribute, object)
        sys.modules[name] = module
sys.path.insert(0, str(__import__('pathlib').Path(script).parent))
sys.argv = [script, *arguments]
runpy.run_path(script, run_name='__main__')
'''

PROBE_RUNNER = r'''
import importlib.abc
import sys
missing, statement = sys.argv[1:]
class Missing(importlib.abc.MetaPathFinder):
    def find_spec(self, fullname, path=None, target=None):
        if fullname.split('.')[0] == missing:
            raise ModuleNotFoundError('injected missing ' + missing, name=missing)
sys.meta_path.insert(0, Missing())
exec(statement)
'''

ELASTIC_RUNNER = r'''
import runpy
import sys
from pathlib import Path
from types import SimpleNamespace
script = Path(sys.argv[1])
sys.path.insert(0, str(script.parent))
namespace = runpy.run_path(str(script))
main = namespace['main']
# Keep real main(), its original stage predicate and output_text(). Replace only
# fixture construction and external solve; no backend or results files are needed.
main.__globals__['bimaterial_strip'] = lambda root: {'solver': {'linear': {}}}
main.__globals__['solve'] = lambda root, case, name, expected: (
    root, SimpleNamespace(returncode=1, stdout='',
                          stderr='not solved: fvm thermal-only stage'))
sys.argv = [str(script), 'unused-solver', 'unused-mpiexec']
sys.exit(main())
'''

# Construct patterns in pieces so the guard cannot match its own source.
FORBIDDEN = re.compile(
    r'\bSKIP_RETURN_CODE\s+' + r'77\b|\b(?:sys\s*\.\s*)?exit\s*\(\s*'
    + r'77\s*\)|\b(?:return|exit)\s+' + r'77\b|\?\s*' + r'77\b'
)
PROPERTIES = {'SKIP_RETURN_CODE', 'WILL_FAIL', 'DISABLED'}
ECAD_TESTS = ('solve_fem_thermal_bow', 'solve_lu_refine_floor',
              'solve_fvm_trace_map', 'solve_copper_trace_map_paths')


def run(command):
    # Build-slot wrappers may queue CTest queries; do not terminate a queued tool.
    timeout = None if command[0] == 'ctest' else 40
    return subprocess.run(command, capture_output=True, text=True, timeout=timeout)


class NoSkipAcceptance(unittest.TestCase):
    def assert_missing(self, process, module):
        details = f'rc={process.returncode}\nstdout:\n{process.stdout}\nstderr:\n{process.stderr}'
        # Separate subtests retain diagnostic-prefix failures even when rc is wrong.
        with self.subTest(check='exit code'):
            self.assertEqual(process.returncode, 1, details)
        with self.subTest(check='diagnostic'):
            self.assertIn('NOSKIP77 missing ' + module, process.stderr, details)
        with self.subTest(check='no skip marker'):
            self.assertIsNone(re.search(r'^SKIP:', process.stdout + '\n' + process.stderr,
                                        re.MULTILINE), details)

    def test_missing_modules(self):
        if OPTIONS.mode == 'solve':
            scripts = [OPTIONS.source / 'tests/solve' / name for name in (
                'test_fem_thermal_bow.py', 'test_fvm_cut_vertex_recon.py',
                'test_fvm_trace_map.py')]
            piece_union = OPTIONS.source / 'tests/solve/test_region_piece_union.py'
            if piece_union.exists():
                scripts.append(piece_union)
        else:
            scripts = [OPTIONS.source / 'tests/contract/test_outputs.py']
        for script in scripts:
            for module in ('numpy', 'h5py'):
                with self.subTest(script=script.name, module=module):
                    self.assert_missing(run([sys.executable, '-c', IMPORT_RUNNER,
                                             module, str(script)]), module)
        if OPTIONS.mode == 'contract':
            for module in ('jsonschema', 'referencing'):
                with self.subTest(script='validate_assembly.py', module=module):
                    self.assert_missing(run([
                        sys.executable, '-c', IMPORT_RUNNER, module,
                        str(OPTIONS.source / 'tests/contract/validate_assembly.py')]), module)

    def test_unavailable_branch(self):
        if OPTIONS.mode == 'solve':
            process = run([sys.executable, '-c', ELASTIC_RUNNER,
                           str(OPTIONS.source / 'tests/solve/test_fvm_elastic_convergence.py')])
            self.assert_missing(process, 'fvm.elastic')
        else:
            # Stand-ins isolate the disabled-solver branch from installed packages.
            process = run([sys.executable, '-c', IMPORT_RUNNER, 'unused_dependency',
                           str(OPTIONS.source / 'tests/contract/test_outputs.py'),
                           'solver', str(OPTIONS.source), 'disabled'])
            self.assert_missing(process, 'chipcae-solve')

    def test_invalid_solver_arguments(self):
        if OPTIONS.mode != 'contract':
            return
        script = OPTIONS.source / 'tests/contract/test_outputs.py'
        with TemporaryDirectory(prefix='noskip-stage2-solver-') as directory:
            root = Path(directory)
            nonexecutable = root / 'nonexecutable'
            nonexecutable.write_text('solver placeholder', encoding='utf-8')
            nonexecutable.chmod(0o644)
            cases = ([], ['solver'], ['solver', str(OPTIONS.source)])
            cases += tuple(['solver', str(OPTIONS.source), executable] for executable in (
                'disabled', '', str(root / 'missing'), str(root), str(nonexecutable)))
            cases += (['solver', str(OPTIONS.source), sys.executable, 'extra'],)
            for arguments in cases:
                with self.subTest(arguments=arguments):
                    process = run([sys.executable, '-c', IMPORT_RUNNER,
                                   'unused_dependency', str(script), *arguments])
                    self.assert_missing(process, 'chipcae-solve')
                    self.assertNotIn('Traceback', process.stderr)

    def test_mpi_only_requires_two_ranks(self):
        if OPTIONS.mode != 'solve':
            return
        if OPTIONS.thermal_ksp_guard is None:
            print('MPI rank rejection not run: thermal KSP target is not generated',
                  file=sys.stderr)
            return
        process = run([str(OPTIONS.thermal_ksp_guard), '--mpi-only'])
        self.assertEqual(process.returncode, 1, process.stdout + process.stderr)
        self.assertIn('NOSKIP77 MPI acceptance requires exactly two ranks', process.stderr)
        self.assertIsNone(re.search(r'^SKIP:', process.stdout + '\n' + process.stderr,
                                    re.MULTILINE))

    def test_no_forbidden_skip_paths(self):
        # Multiline/whitespace variants must not evade the recursive guard.
        for sample in ('SKIP_RETURN_CODE\n  ' + '77', 'sys.exit( ' + '77 )',
                       'exit(\n' + '77\n)', 'return\t' + '77',
                       'exit ' + '77', '?\n' + '77 : status'):
            self.assertIsNotNone(FORBIDDEN.search(sample), repr(sample))
        for sample in ('sys.exit(1)', 'returncode == 77', 'returns 77',
                       'thermal_bow exits 77', '{.71, .77, .19}'):
            self.assertIsNone(FORBIDDEN.search(sample), sample)
        hits = []
        for tree in ('solve', 'contract'):
            directory = OPTIONS.source / 'tests' / tree
            for path in sorted(directory.rglob('*')):
                if not path.is_file():
                    continue
                if tree == 'contract' and path.relative_to(directory).parts[0] == 'fixtures':
                    continue
                if path.name != 'CMakeLists.txt' and path.suffix not in ('.cmake', '.py', '.cpp', '.md'):
                    continue
                content = path.read_text(encoding='utf-8')
                for match in FORBIDDEN.finditer(content):
                    line = content.count('\n', 0, match.start()) + 1
                    hits.append(f'{path.relative_to(OPTIONS.source)}:{line}: {match.group()}')
        # ECAD registration is already fixed at the starting HEAD: no allowlist.
        self.assertFalse(hits, 'forbidden skip paths:\n' + '\n'.join(hits))

    def test_guard_scans_both_trees(self):
        with TemporaryDirectory(prefix='noskip-stage2-guard-') as directory:
            source = Path(directory)
            solve = source / 'tests/solve'
            contract = source / 'tests/contract'
            fixtures = contract / 'fixtures/nested'
            solve.mkdir(parents=True)
            fixtures.mkdir(parents=True)
            marker = 'sys.exit(' + '77)\n'
            (fixtures / 'ignored.md').write_text(marker, encoding='utf-8')
            with patch.object(OPTIONS, 'source', source):
                for mode in ('solve', 'contract'):
                    with self.subTest(mode=mode), patch.object(OPTIONS, 'mode', mode):
                        self.test_no_forbidden_skip_paths()
                        for tree in (solve, contract):
                            path = tree / 'forbidden.py'
                            path.write_text(marker, encoding='utf-8')
                            try:
                                with self.subTest(tree=tree.name), self.assertRaisesRegex(
                                        AssertionError, re.escape(str(path.relative_to(source)))):
                                    self.test_no_forbidden_skip_paths()
                            finally:
                                path.unlink()

    def test_ctest_properties_and_registration(self):
        process = run(['ctest', '--test-dir', str(OPTIONS.build), '-C', OPTIONS.config,
                       '-N', '--show-only=json-v1'])
        self.assertEqual(process.returncode, 0, process.stdout + process.stderr)
        tests = json.loads(process.stdout)['tests']
        names = [test['name'] for test in tests]
        if OPTIONS.mode == 'solve':
            guarded = ('solve_fvm_elastic_convergence', 'solve_fvm_cut_vertex_recon',
                       'solve_fvm_thermal_ksp_guard', 'solve_fvm_thermal_ksp_guard_np2',
                       'solve_region_piece_union', 'solve_region_piece_union_fvm_baselines',
                       'solve_noskip_stage2_skip77')
            self.assertEqual(names.count('solve_noskip_stage2_skip77'), 1)
            if not OPTIONS.ecad:
                for name in ECAD_TESTS:
                    with self.subTest(ecad=name):
                        self.assertNotIn(name, names)
        else:
            guarded = ('contract_output_desktop', 'contract_output_solver',
                       'contract_assembly_schema', 'contract_noskip_stage2_skip77')
            self.assertEqual(names.count('contract_noskip_stage2_skip77'), 1)
            with self.subTest(registration='desktop'):
                self.assertEqual(names.count('contract_output_desktop'), 1)
            with self.subTest(registration='solver backend target'):
                self.assertEqual(names.count('contract_output_solver'), OPTIONS.solver_backend_target)
            schema = run([sys.executable, '-c', 'import jsonschema, referencing'])
            with self.subTest(registration='schema dependencies'):
                self.assertEqual(names.count('contract_assembly_schema'),
                                 int(schema.returncode == 0), schema.stderr)
        for test in tests:
            if test['name'] in guarded:
                with self.subTest(properties=test['name']):
                    properties = {prop['name'] for prop in test.get('properties', [])}
                    self.assertFalse(properties & PROPERTIES,
                                     f"{test['name']}: {properties & PROPERTIES}")

    def test_dependency_probes(self):
        if OPTIONS.mode == 'solve':
            statement, modules = 'import numpy, h5py', ('numpy', 'h5py')
        else:
            statement, modules = 'import jsonschema, referencing', ('jsonschema', 'referencing')
        process = run([sys.executable, '-c', statement])
        if OPTIONS.mode == 'solve':
            # Numerical dependencies are mandatory when these tests are registered.
            self.assertEqual(process.returncode, 0, process.stderr)
        # Schema dependencies are optional: their ordinary probe result controls
        # registration above. A failed schema probe means no registration + STATUS,
        # while missing numpy/h5py fails when the numerical tests run.
        for module in modules:
            with self.subTest(probe=statement, hidden=module):
                hidden = run([sys.executable, '-c', PROBE_RUNNER, module, statement])
                self.assertNotEqual(hidden.returncode, 0, hidden.stdout + hidden.stderr)
                self.assertIn(module, hidden.stderr)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('build', type=Path)
    parser.add_argument('--config', default='Release')
    parser.add_argument('--mode', choices=('solve', 'contract'), default='solve')
    parser.add_argument('--solver-target', dest='solver_backend_target', type=int,
                        choices=(0, 1), default=0,
                        help='whether the chipcae_solve_backend target exists')
    parser.add_argument('--thermal-ksp-guard', type=Path)
    parser.add_argument('--ecad', type=int, choices=(0, 1), default=0)
    OPTIONS = parser.parse_args()
    unittest.main(argv=[sys.argv[0]], verbosity=2)
