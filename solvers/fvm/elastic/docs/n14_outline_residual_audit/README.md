# N14 outline residual audit: test-first acceptance

Only the automated acceptance tests are present in this commit. The collector,
verifier, collected evidence and diagnostic report remain to be implemented.
Missing audit artifacts are assertion failures, never skips. These tests do not
change or register any CTest gate, run Mac jobs, or replace the original fixture.

Run from the repository root. The runner and all generated artifacts stay outside
the repository. `CHIPCAE_AUDIT_TEST_TMP` optionally selects a scratch parent.
The locked main for this pass is `b079ce13b2260ced653a47e01f996f6150592297`.

```bash
export CHIPCAE_AUDIT_TEST_REPO="$PWD"
runner=$(mktemp "${TMPDIR:-/tmp}/n14-audit-acceptance.XXXXXX.py")
python3 -B - "$runner" <<'PY'
from pathlib import Path
import sys

readme = Path('solvers/fvm/elastic/docs/n14_outline_residual_audit/README.md')
source = readme.read_text().split('```python acceptance\n', 1)[1].split('\n```', 1)[0]
Path(sys.argv[1]).write_text(source + '\n')
PY
python3 -B "$runner" -v
```

The tests exercise the brief's real `collect` and `verify` command lines without
mocking builds, dependencies, the original driver or its results. Collection runs
once per test process and is shared by generated-evidence tests. No outer timeout
is added: queued builds and original solver timeouts retain their own behavior.
An absent collector fails before dispatch. A genuine gate failure may appear in
valid evidence; it must not be replaced with a passing comparison.

For mutation tests, the local evidence vocabulary is `rounds` (list), `round_id`,
`cumulative_iterations`, `round_start_threshold`, `physical_threshold`,
`input_hashes` (named SHA-256 strings), `reference.comparison_base` (full SHA),
`resources` (records), and stage fields `exact_convex_reached` (boolean) and
`comparison_outcome` (`pass` or `not_reached`, among other outcomes). Records may
be nested; these tests do not prescribe the rest of the evidence schema.
Each negative test first requires acceptance of the unmodified collected file,
then corrupts one requirement in a temporary copy. Rejection must be a normal nonzero
exit with a diagnostic, rather than a Python exception or an unknown subcommand.
Thus a verifier that rejects every file cannot satisfy the negative tests.

```python acceptance
import copy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


LOCKED_TIP = 'b079ce13b2260ced653a47e01f996f6150592297'
REPO = Path(os.environ.get('CHIPCAE_AUDIT_TEST_REPO', Path.cwd())).resolve()
AUDIT = REPO / 'solvers/fvm/elastic/docs/n14_outline_residual_audit'
TOOL = AUDIT / 'reproduce.py'


def fields(value, name):
    """Yield mutable owners of a named field without fixing record nesting."""
    if isinstance(value, dict):
        for key, child in value.items():
            if key == name:
                yield value
            yield from fields(child, name)
    elif isinstance(value, list):
        for child in value:
            yield from fields(child, name)


class OutlineResidualAuditAcceptance(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.scratch = tempfile.TemporaryDirectory(
            prefix='n14-audit-acceptance-', dir=os.environ.get('CHIPCAE_AUDIT_TEST_TMP'))
        cls.addClassCleanup(cls.scratch.cleanup)
        cls.root = Path(cls.scratch.name)
        cls.collected = None
        cls.collection_attempted = False
        cls.collection_result = None

    def invoke(self, *arguments):
        self.assertTrue(
            TOOL.is_file(),
            'missing audit CLI reproduce.py: collect/verify are not implemented')
        self.assertFalse(os.environ.get('PYTHONOPTIMIZE'),
                         'acceptance requires the original Python assertions enabled')
        command = [sys.executable, '-B', str(TOOL), *map(str, arguments)]
        result = subprocess.run(command, cwd=REPO, text=True, capture_output=True)
        detail = (f'command: {command!r}\nexit: {result.returncode}\n'
                  f'stdout:\n{result.stdout}\nstderr:\n{result.stderr}')
        return result, detail

    def verify_ok(self, path):
        result, detail = self.invoke('verify', '--input', path)
        self.assertEqual(result.returncode, 0, detail)

    def generated(self):
#Check the interface before any potentially costly dispatch.
        self.assertTrue(
            TOOL.is_file(),
            'missing audit CLI reproduce.py: collect/verify are not implemented')
        cls = type(self)
        if not cls.collection_attempted:
            cls.collection_attempted = True
            out = cls.root / 'collected'
            out.mkdir()
            cls.collection_result = self.invoke(
                'collect', '--tip', LOCKED_TIP, '--out', out)
            cls.collected = out / 'evidence.json'
        result, detail = cls.collection_result
        self.assertEqual(result.returncode, 0, detail)
        self.assertTrue(cls.collected.is_file(),
                        'collect succeeded without writing evidence.json')
        self.verify_ok(cls.collected)
        evidence = json.loads(cls.collected.read_text())
        self.assertIsInstance(evidence, dict)
        self.assertIn('schema_version', evidence)
        return evidence

    def owner(self, evidence, field, predicate=lambda value: True):
        matches = [record for record in fields(evidence, field)
                   if predicate(record[field])]
        self.assertTrue(matches, f'complete evidence lacks observable {field}')
        return matches[0]

    def round_list(self, evidence):
        return self.owner(evidence, 'rounds', lambda value:
                          isinstance(value, list) and bool(value))['rounds']

    def reject_mutation(self, mutate):
        evidence = copy.deepcopy(self.generated())
        before = json.dumps(evidence, sort_keys=True, allow_nan=False)
        mutate(evidence)
        after = json.dumps(evidence, sort_keys=True, allow_nan=False)
        self.assertNotEqual(before, after, 'negative test did not change evidence')
        path = self.root / (self.id().rsplit('.', 1)[-1] + '.json')
        path.write_text(after + '\n')
        result, detail = self.invoke('verify', '--input', path)
        self.assertGreater(result.returncode, 0, detail)
        diagnostic = result.stdout + result.stderr
        self.assertTrue(diagnostic.strip(), 'rejection must explain invalid evidence')
        for unexpected in ('Traceback (most recent call last)', 'unrecognized arguments',
                           "invalid choice: 'verify'", "can't open file"):
            self.assertNotIn(unexpected, diagnostic, detail)

    def test_01_collect_and_verify_generated_evidence(self):
        self.generated()

    def test_02_verify_committed_evidence(self):
        path = AUDIT / 'evidence.json'
        self.assertTrue(path.is_file(),
                        'missing committed evidence.json: no collected audit evidence')
        self.verify_ok(path)

    def test_03_verify_rejects_deleted_round(self):
        def mutate(evidence):
            self.round_list(evidence).pop()
        self.reject_mutation(mutate)

    def test_04_verify_rejects_not_reached_comparison_marked_pass(self):
        def mutate(evidence):
            candidates = [stage for stage in fields(evidence, 'exact_convex_reached')
                          if 'comparison_outcome' in stage]
            self.assertTrue(candidates, 'complete evidence lacks comparison stages')
            stage = next((stage for stage in candidates
                          if stage['exact_convex_reached'] is False), candidates[0])
#Also works on a box where all original comparisons were reached:
#declare this stage not reached while claiming its comparison passed.
            stage['exact_convex_reached'] = False
            stage['comparison_outcome'] = 'pass'
        self.reject_mutation(mutate)

    def test_05_verify_rejects_changed_input_hash(self):
        def mutate(evidence):
            hashes = self.owner(evidence, 'input_hashes', lambda value:
                                isinstance(value, dict) and bool(value))['input_hashes']
            key = next(iter(hashes))
            self.assertRegex(hashes[key], r'^[0-9a-f]{64}$')
            hashes[key] = ('1' if hashes[key][0] == '0' else '0') + hashes[key][1:]
        self.reject_mutation(mutate)

    def test_06_verify_rejects_invalid_reference_provenance(self):
        def mutate(evidence):
            reference = self.owner(evidence, 'reference', lambda value:
                                   isinstance(value, dict) and
                                   'comparison_base' in value)['reference']
            self.assertRegex(reference['comparison_base'], r'^[0-9a-f]{40}$')
            reference['comparison_base'] = '0' * 40
        self.reject_mutation(mutate)

    def test_07_verify_rejects_inconsistent_round_start_threshold(self):
        def mutate(evidence):
            record = self.owner(evidence, 'round_start_threshold', lambda value:
                                isinstance(value, (int, float)) and value > 0)
            record['round_start_threshold'] += max(1.0, record['round_start_threshold'])
        self.reject_mutation(mutate)

    def test_08_verify_rejects_inconsistent_physical_threshold(self):
        def mutate(evidence):
            record = self.owner(evidence, 'physical_threshold', lambda value:
                                isinstance(value, (int, float)) and value > 0)
            record['physical_threshold'] += max(1.0, record['physical_threshold'])
        self.reject_mutation(mutate)

    def test_09_verify_rejects_missing_resource_records(self):
        def mutate(evidence):
            record = self.owner(evidence, 'resources', lambda value:
                                isinstance(value, (dict, list)) and bool(value))
            del record['resources']
        self.reject_mutation(mutate)

    def test_10_verify_rejects_duplicate_round_id(self):
        def mutate(evidence):
            rounds = self.round_list(evidence)
            self.assertIn('round_id', rounds[0])
            rounds.append(copy.deepcopy(rounds[0]))
        self.reject_mutation(mutate)

    def test_11_verify_rejects_inconsistent_cumulative_iterations(self):
        def mutate(evidence):
            record = self.owner(evidence, 'cumulative_iterations', lambda value:
                                isinstance(value, int) and not isinstance(value, bool))
            record['cumulative_iterations'] += 1
        self.reject_mutation(mutate)


if __name__ == '__main__':
    unittest.main()
```
