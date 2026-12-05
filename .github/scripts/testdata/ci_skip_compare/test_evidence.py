"""Black-box checks of the production artifact writer and exact-set assertions."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from acceptance_data import GROUPS, OCCT_REASSIGNED, CATEGORY_1
from test_cli import FVM, SCRIPT, case, write_xml


EVIDENCE = SCRIPT.with_name('ci_gate_evidence.py')


class EvidenceAcceptance(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='cleanup-evidence-')
        self.addCleanup(self.temp.cleanup)
        self.folder = Path(self.temp.name)
        self.job = 'petsc-fvm-gate'
        self.names = GROUPS[self.job] | set(FVM)
        self.env = dict(os.environ, GITHUB_JOB=self.job, GITHUB_SHA='a'*40,
                        GITHUB_RUN_ID='123', GITHUB_RUN_ATTEMPT='2')

    def run_evidence(self, action, *extra, expected=0):
        proc = subprocess.run([sys.executable, str(EVIDENCE), action, self.job,
                               str(self.folder), *map(str, extra)],
                              env=self.env, capture_output=True, text=True, timeout=10)
        self.assertEqual(proc.returncode == 0, expected == 0, proc.stdout + proc.stderr)
        return proc

    def test_reassignment_preserves_all_historical_names_and_unique_ownership(self):
        self.assertEqual(OCCT_REASSIGNED, {
            'import_assembly_accept', 'import_assembly_accept_default',
            'import_assembly_exit6', 'import_assembly_split_report'})
        self.assertEqual(GROUPS['petsc-fvm-gate'] | OCCT_REASSIGNED, CATEGORY_1)
        self.assertTrue(OCCT_REASSIGNED <= GROUPS['occt-step-gate'])
        self.assertIn('assembly_no_occt', GROUPS['petsc-fvm-gate'])
        self.assertNotIn('assembly_no_occt', GROUPS['occt-step-gate'])
        seen = set()
        for names in GROUPS.values():
            self.assertFalse(seen & names)
            seen |= names
        self.assertEqual(len(seen), 52)

    def test_prepare_finish_and_single_shared_timing_artifact(self):
        self.run_evidence('prepare')
        self.assertEqual(set((self.folder/'required-names.txt').read_text().splitlines()),
                         self.names)
        self.assertEqual(json.loads((self.folder/'metadata.json').read_text()),
                         dict(job_id=self.job, sha='a'*40, run_id='123', run_attempt='2'))
        write_xml(self.folder/'junit-fvm-acceptance.xml', [case(n) for n in FVM])
        write_xml(self.folder/'junit-skip-cleanup.xml',
                  [case(n) for n in sorted(self.names - set(FVM))])
        timing = self.folder/'parent-timings.txt'
        timing.write_text('Dependencies: seconds=1\n')
        self.run_evidence('finish', '--timings', timing)
        self.assertFalse((self.folder/'timings.txt').exists())
        self.assertIn('Total wall: seconds=', timing.read_text())
        self.assertEqual(set((self.folder/'coverage-names.txt').read_text().splitlines()),
                         self.names)

    def test_exact_selection_rejects_extra_missing_duplicate_and_wrong_case(self):
        self.run_evidence('prepare')
        path = self.folder/'selection.json'
        selected = sorted(self.names)
        for names, expected in ((selected, 0), (selected[:-1], 1),
                                (selected+['unexpected'], 1), (selected+[selected[0]], 1),
                                ([n.upper() for n in selected], 1)):
            with self.subTest(names=names):
                path.write_text(json.dumps({'tests': [{'name': n} for n in names]}))
                self.run_evidence('selection', '--selection', path, expected=expected)

    def test_finish_rejects_skipped_disabled_failed_missing_or_extra_case(self):
        self.run_evidence('prepare')
        missing = sorted(self.names)[0]
        for state in ('skipped', 'disabled', 'failure', 'error', 'missing', 'extra'):
            with self.subTest(state=state):
                nodes = [case(n) for n in sorted(self.names - {missing})]
                if state != 'missing':
                    nodes.append(case(missing, 'passed' if state == 'extra' else state))
                if state == 'extra':
                    nodes.append(case('unexpected'))
                write_xml(self.folder/'junit.xml', nodes)
                self.run_evidence('finish', expected=1)


if __name__ == '__main__':
    unittest.main(verbosity=2)
