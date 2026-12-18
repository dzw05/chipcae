# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 Zhiwei Duan
"""Test-first acceptance contract using synthetic artifacts only.

Missing implementation is an assertion failure, never an import/discovery error.
No assumptions are made about judge's private report structure or fixed-row encoding.
"""

from __future__ import annotations

import ast
import contextlib
import hashlib
import importlib
import io
import json
import os
from pathlib import Path
import re
import runpy
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

import yaml
from unittest.mock import patch

from tools.vv.ctest_skip_audit import read_junit

ROOT = Path(__file__).resolve().parents[2]
DATA = Path(__file__).resolve().parent / 'data' / 'mac_highmem_accept'
SCRIPT = ROOT / 'tools' / 'vv' / 'mac_highmem_accept.py'
DEFAULT_NODES = ROOT / 'tests' / 'vv' / 'mac_highmem_nodes.tsv'
FILES = ('junit-highmem.xml', 'junit-fvm-acceptance.xml', 'junit-mpi.xml',
         'junit-mpi-unlabeled.xml', 'junit-rest.xml')
COLUMNS = ('node', 'test_or_prefix', 'match', 'junit_file', 'tier', 'gate_source', 'reference')
ROW = ('N2', 'fvm_fvm_case_e2e', 'exact', 'junit-fvm-acceptance.xml',
       'mandatory', 'tests/vv/test_mac_highmem_accept.py', '回归（无独立参考）')
SHA = 'a' * 40
BASE_SHA = 'b' * 40
REFERENCE = f'PieceUnion main reference: base={BASE_SHA}; method=synthetic merge base; tested={SHA}'
NODE_ORDER = ['N2', 'N7', 'N11', 'N4', 'N14', 'C13', '真实板']


class MacHighmemAcceptTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='mac highmem acceptance ')
        self.addCleanup(temporary.cleanup)
        self.temp = Path(temporary.name).resolve()
        self.artifacts = self.temp / 'artifacts with spaces'
        shutil.copytree(DATA / 'run_ok', self.artifacts)
        self.nodes = self.temp / 'nodes.tsv'
        self._nodes([ROW])

    def _module(self):
        self.assertTrue(SCRIPT.is_file(), 'Missing feature: tools/vv/mac_highmem_accept.py')
        return importlib.import_module('tools.vv.mac_highmem_accept')

    def _nodes(self, rows):
        self.nodes.write_text('# ' + '\t'.join(COLUMNS) + '\n' +
                              ''.join('\t'.join(row) + '\n' for row in rows), encoding='utf-8')

    def _args(self, *, default=False, listing=True, log=True):
        args = ['--artifacts', str(self.artifacts), '--run-meta', str(self.artifacts / 'run.json')]
        if not default:
            args += ['--nodes', str(self.nodes)]
        if listing:
            args += ['--ctest-n', str(self.artifacts / 'ctest-N.txt')]
        if log:
            args += ['--job-log', str(self.artifacts / 'job.log')]
        return args

    def _cli(self, args=None, *, cwd=None):
        self.assertTrue(SCRIPT.is_file(), 'Missing feature: executable acceptance CLI')
        env = os.environ.copy()
        env.pop('PYTHONPATH', None)
        result = subprocess.run([sys.executable, str(SCRIPT), *(self._args() if args is None else args)],
                                cwd=cwd or ROOT, env=env, capture_output=True,
                                encoding='utf-8', timeout=10)
        self.assertNotIn('Traceback', result.stdout + result.stderr)
        self.assertNotIn('No module named', result.stderr)
        return result

    def _run(self, code, **kwargs):
        result = self._cli(self._args(**kwargs))
        self.assertEqual(result.returncode, code, result.stdout + result.stderr)
        conclusion = {0: 'PASS', 1: 'FAIL', 3: 'SKIP'}[code]
        self.assertEqual(result.stdout.splitlines()[-1], f'总结论: {conclusion} 退出码={code}')
        return result.stdout

    def _details(self, text):
        body = text.split('## 明细', 1)[1].split('## 节点结论', 1)[0]
        return [line.split('\t') for line in body.splitlines()
                if line.split('\t')[0] in NODE_ORDER]

    def _verdict(self, text, verdict):
        rows = self._details(text)
        self.assertEqual(len(rows), 1, rows)
        self.assertEqual(rows[0][:7], list(ROW))
        self.assertEqual(rows[0][9], verdict, rows)
        if verdict == 'SKIP':
            self.assertTrue('\t'.join(rows[0][10:]).strip(), 'SKIP must explain its reason')
        return rows[0]

    def _fixture(self, name):
        shutil.copyfile(DATA / name, self.artifacts / ROW[3])

    def _xml(self, text, filename=ROW[3]):
        (self.artifacts / filename).write_text('<testsuite>' + text + '</testsuite>\n', encoding='utf-8')

    def _meta(self, **changes):
        path = self.artifacts / 'run.json'
        data = json.loads(path.read_text(encoding='utf-8'))
        data.update(changes)
        path.write_text(json.dumps(data), encoding='utf-8')

    def _missing_key(self, key, code):
        path = self.artifacts / 'run.json'
        data = json.loads(path.read_text(encoding='utf-8'))
        del data[key]
        path.write_text(json.dumps(data), encoding='utf-8')
        if code == 2:
            result = self._invalid()
            self.assertIn(key, result.stderr)
        else:
            text = self._run(3)
            self.assertIn('未提供', text)
            self._verdict(text, 'PASS')

    def _invalid(self, args=None):
        result = self._cli(args)
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertTrue(result.stderr.strip(), 'Invalid input requires a useful diagnostic')
        self.assertNotIn('总结论: PASS', result.stdout)
        return result

    def test_all_pass_with_complete_evidence_exits_zero(self):
        self._fixture('passed.xml')
        row = self._verdict(self._run(0), 'PASS')
        self.assertEqual(row[7], 'Passed')
        self.assertAlmostEqual(float(row[8]), 1.25, delta=1e-12)

    def test_failed_exits_one_and_reports_duration(self):
        self._fixture('failed.xml')
        row = self._verdict(self._run(1), 'FAIL')
        self.assertEqual(row[7], 'Failed')
        self.assertAlmostEqual(float(row[8]), 2.5, delta=1e-12)

    def test_missing_designated_file_is_skip(self):
        (self.artifacts / ROW[3]).unlink()
        self._verdict(self._run(3), 'SKIP')

    def test_missing_designated_name_is_skip(self):
        self._fixture('missing.xml')
        self._verdict(self._run(3), 'SKIP')

    def test_skipped_is_skip_even_with_run_status(self):
        self._fixture('skipped.xml')
        row = self._verdict(self._run(3), 'SKIP')
        self.assertEqual(row[7], 'Skipped')
        self.assertAlmostEqual(float(row[8]), 3.75, delta=1e-12)

    def test_notrun_is_skip(self):
        self._fixture('notrun.xml')
        self.assertEqual(self._verdict(self._run(3), 'SKIP')[7], 'NotRun')

    def test_empty_prefix_expansion_has_one_skip_placeholder(self):
        self._nodes([('N11', 'import_assembly_absent_', 'prefix', 'junit-rest.xml',
                      'informational', ROW[5], ROW[6])])
        rows = self._details(self._run(3))
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0][9], 'SKIP')

    def test_malformed_junit_is_invalid(self):
        self._fixture('malformed.xml')
        self.assertIn('JUnit', self._invalid().stderr)

    def test_nonexistent_artifacts_is_invalid(self):
        args = self._args()
        args[1] = str(self.temp / 'absent')
        self._invalid(args)

    def test_artifacts_regular_file_is_invalid(self):
        args = self._args()
        args[1] = str(self.nodes)
        self._invalid(args)

    def test_missing_ctest_listing_is_evidence_gap(self):
        self.assertRegex(self._run(3, listing=False), r'ctest -N[:：]\s*未提供')

    def test_ctest_listing_without_total_is_invalid(self):
        (self.artifacts / 'ctest-N.txt').write_text('  Test #1: fvm_fvm_case_e2e\n')
        self._invalid()

    def test_ctest_listing_count_mismatch_is_invalid(self):
        (self.artifacts / 'ctest-N.txt').write_text('Test #1: fvm_fvm_case_e2e\nTotal Tests: 2\n')
        self._invalid()

    def test_supplied_nonexistent_ctest_listing_is_invalid(self):
        (self.artifacts / 'ctest-N.txt').unlink()
        self._invalid()

    def test_metadata_missing_database_id_is_invalid(self):
        self._missing_key('databaseId', 2)

    def test_metadata_missing_head_sha_is_invalid(self):
        self._missing_key('headSha', 2)

    def test_metadata_missing_event_is_invalid(self):
        self._missing_key('event', 2)

    def test_metadata_missing_conclusion_is_invalid(self):
        self._missing_key('conclusion', 2)

    def test_metadata_missing_url_is_evidence_gap(self):
        self._missing_key('url', 3)

    def test_metadata_missing_created_at_is_evidence_gap(self):
        self._missing_key('createdAt', 3)

    def test_metadata_missing_updated_at_is_evidence_gap(self):
        self._missing_key('updatedAt', 3)

    def test_metadata_missing_status_is_evidence_gap(self):
        self._missing_key('status', 3)

    def test_metadata_boolean_id_is_invalid(self):
        self._meta(databaseId=True)
        self._invalid()

    def test_metadata_noninteger_id_is_invalid(self):
        for value in ('47726912013', 1.5, None):
            with self.subTest(value=value):
                self._meta(databaseId=value)
                self._invalid()

    def test_metadata_bad_sha_is_invalid(self):
        for value in ('a'*39, 'g'*40, 42):
            with self.subTest(value=value):
                self._meta(headSha=value)
                self._invalid()

    def test_metadata_required_strings_reject_wrong_types(self):
        for key in ('event', 'conclusion'):
            with self.subTest(key=key):
                self._meta(**{key: None})
                self._invalid()
                self._meta(**{key: 'success'})

    def test_metadata_top_level_array_is_invalid(self):
        (self.artifacts / 'run.json').write_text('[]\n')
        self._invalid()

    def test_metadata_malformed_json_is_invalid(self):
        (self.artifacts / 'run.json').write_text('{')
        self._invalid()

    def test_unsuccessful_run_conclusion_is_informational(self):
        self._meta(conclusion='failure')
        text = self._run(0)
        self.assertIn('运行结论: failure', text)
        self._verdict(text, 'PASS')

    def test_log_zero_matches_is_evidence_skip(self):
        (self.artifacts / 'job.log').write_text('synthetic log without baseline\n')
        self.assertIn('SKIP', self._run(3).split('## 明细')[0])

    def test_omitted_job_log_is_evidence_skip(self):
        self.assertIn('SKIP', self._run(3, log=False).split('## 明细')[0])

    def test_log_one_match_preserves_original_whitespace(self):
        line = REFERENCE.replace('synthetic merge base', '  synthetic  merge base  ')
        (self.artifacts / 'job.log').write_text('2026-12-07T00:00:00Z step\t' + line + '\n')
        self.assertIn(line, self._run(0))

    def test_log_identical_repeats_records_occurrence_count(self):
        (self.artifacts / 'job.log').write_text(''.join(f'timestamp-{i} {REFERENCE}\n' for i in range(3)))
        header = self._run(0).split('## 明细')[0]
        self.assertEqual(header.count(REFERENCE), 1)
        self.assertRegex(header, r'(?:3\s*次|(?:count|occurrences)\s*[:=]\s*3)')

    def test_log_conflicting_repeats_is_invalid(self):
        (self.artifacts / 'job.log').write_text(REFERENCE + '\n' + REFERENCE.replace(BASE_SHA, 'c'*40) + '\n')
        self._invalid()

    def test_duplicate_final_failure_wins(self):
        self._xml('<testcase name="fvm_fvm_case_e2e" status="run" time="1"/>'
                  '<testcase name="fvm_fvm_case_e2e" status="fail" time="2"/>')
        self._verdict(self._run(1), 'FAIL')

    def test_duplicate_final_pass_wins_without_extra_detail(self):
        self._xml('<testcase name="fvm_fvm_case_e2e" status="fail" time="1"/>'
                  '<testcase name="fvm_fvm_case_e2e" status="run" time="2"/>')
        self._verdict(self._run(0), 'PASS')

    def test_other_file_cannot_supply_missing_designated_name(self):
        self._fixture('missing.xml')
        shutil.copyfile(DATA / 'passed.xml', self.artifacts / 'junit-rest.xml')
        self._verdict(self._run(3), 'SKIP')

    def test_other_file_cannot_supply_missing_designated_file(self):
        (self.artifacts / ROW[3]).unlink()
        shutil.copyfile(DATA / 'passed.xml', self.artifacts / 'junit-rest.xml')
        self._verdict(self._run(3), 'SKIP')

    def test_other_file_cannot_override_designated_failure(self):
        self._fixture('failed.xml')
        shutil.copyfile(DATA / 'passed.xml', self.artifacts / 'junit-rest.xml')
        self._verdict(self._run(1), 'FAIL')

    def test_prefix_requires_matching_ctest_registration(self):
        self._nodes([('N11', 'import_assembly_', 'prefix', 'junit-rest.xml', 'informational', ROW[5], ROW[6])])
        (self.artifacts / 'ctest-N.txt').write_text('Test #1: unrelated\nTotal Tests: 1\n')
        rows = self._details(self._run(3))
        self.assertTrue(rows)
        self.assertTrue(all(row[9] == 'SKIP' for row in rows))

    def test_prefix_failure_has_priority_over_missing_ctest_registration(self):
        self._nodes([('N11', 'import_assembly_', 'prefix', 'junit-rest.xml',
                      'informational', ROW[5], ROW[6])])
        self._xml('<testcase name="import_assembly_failed" status="fail" time="2"/>',
                  'junit-rest.xml')
        (self.artifacts / 'ctest-N.txt').write_text('Test #1: unrelated\nTotal Tests: 1\n')
        row, = self._details(self._run(1))
        self.assertEqual(row[7], 'Failed')
        self.assertEqual(row[9], 'FAIL')

    def test_prefix_failure_has_priority_over_omitted_ctest_listing(self):
        self._nodes([('N11', 'import_assembly_', 'prefix', 'junit-rest.xml',
                      'informational', ROW[5], ROW[6])])
        self._xml('<testcase name="import_assembly_failed" status="fail" time="2"/>',
                  'junit-rest.xml')
        row, = self._details(self._run(1, listing=False))
        self.assertEqual(row[7], 'Failed')
        self.assertEqual(row[9], 'FAIL')

    def test_prefix_sorts_names_after_duplicate_normalization(self):
        row = ('N11', 'import_assembly_', 'prefix', 'junit-rest.xml', 'informational', ROW[5], ROW[6])
        self._nodes([row])
        self._xml('<testcase name="import_assembly_z" status="fail" time="9"/>'
                  '<testcase name="import_assembly_a" status="run" time="1"/>'
                  '<testcase name="import_assembly_z" status="run" time="2"/>', 'junit-rest.xml')
        (self.artifacts / 'ctest-N.txt').write_text('Test #1: import_assembly_a\nTest #2: import_assembly_z\nTotal Tests: 2\n')
        rows = self._details(self._run(0))
        self.assertEqual(len(rows), 2)
        self.assertEqual([r[:7] for r in rows], [list(row), list(row)])
        self.assertEqual([r[9] for r in rows], ['PASS', 'PASS'])
        for actual, expected in zip([float(r[8]) for r in rows], [1.0, 2.0]):
            self.assertAlmostEqual(actual, expected, delta=1e-12)

    def test_hyphenated_names_are_literal_exact_keys(self):
        row = ('N7', 'solve_fvm_elastic_ksp_diagnostics-jacobi', 'exact', 'junit-rest.xml',
               'informational', ROW[5], ROW[6])
        self._nodes([row])
        self._xml('<testcase name="solve_fvm_elastic_ksp_diagnostics-jacobi" status="run" time="1"/>'
                  '<testcase name="solve_fvm_elastic_ksp_diagnosticsXjacobi" status="fail" time="2"/>', 'junit-rest.xml')
        self.assertEqual(self._details(self._run(0))[0][9], 'PASS')

    def test_ctest_passed_expected_failure_is_pass(self):
        self._nodes([('N4', 'tracemap_fvm_slab_series_xfail', 'exact', 'junit-rest.xml',
                      'informational', ROW[5], ROW[6])])
        self.assertEqual(self._details(self._run(0))[0][9], 'PASS')

    def test_informational_failure_makes_node_and_overall_fail(self):
        self._nodes([ROW, ('N2', 'vv_f1130_rehearsal_unit', 'exact', 'junit-rest.xml',
                           'informational', ROW[5], ROW[6])])
        self._xml('<testcase name="vv_f1130_rehearsal_unit" status="fail" time="1"/>', 'junit-rest.xml')
        text = self._run(1)
        self.assertRegex(text, r'(?m)^N2\tFAIL\t')

    def test_failure_has_priority_over_evidence_gap(self):
        self._fixture('failed.xml')
        self._verdict(self._run(1, listing=False, log=False), 'FAIL')

    def test_load_nodes_preserves_fields_and_input_order(self):
        module = self._module()
        other = ('N7', 'solve_fvm_elastic', *ROW[2:])
        self._nodes([other, ROW])
        self.assertEqual(module.load_nodes(self.nodes), [dict(zip(COLUMNS, other)), dict(zip(COLUMNS, ROW))])

    def test_judge_and_render_use_designated_normalized_records(self):
        module = self._module()
        nodes = module.load_nodes(self.nodes)
        records = {name: read_junit(self.artifacts / name)[0] for name in FILES}
        records[ROW[3]] = read_junit(DATA / 'failed.xml')[0]
        text = module.render(module.judge(nodes, records, {'fvm_fvm_case_e2e'}))
        self._verdict(text, 'FAIL')
        self.assertRegex(text, r'(?m)^N2\tFAIL\t')

    def test_load_nodes_rejects_duplicate_identity(self):
        module = self._module()
        self._nodes([ROW, ROW])
        with self.assertRaises(ValueError):
            module.load_nodes(self.nodes)

    def test_load_nodes_rejects_wrong_width(self):
        module = self._module()
        for row in (ROW[:-1], (*ROW, 'extra')):
            with self.subTest(width=len(row)):
                self._nodes([row])
                with self.assertRaises(ValueError):
                    module.load_nodes(self.nodes)

    def test_load_nodes_rejects_empty_fields(self):
        module = self._module()
        for index in range(7):
            with self.subTest(column=COLUMNS[index]):
                row = list(ROW)
                row[index] = ''
                self._nodes([row])
                with self.assertRaises(ValueError):
                    module.load_nodes(self.nodes)

    def test_load_nodes_rejects_unknown_nodes_enums_and_files(self):
        module = self._module()
        for index, value in ((0, 'N99'), (2, 'regex'), (3, 'junit-unknown.xml'), (4, 'optional')):
            with self.subTest(column=COLUMNS[index]):
                row = list(ROW)
                row[index] = value
                self._nodes([row])
                with self.assertRaises(ValueError):
                    module.load_nodes(self.nodes)

    def test_malformed_tsv_cli_is_invalid_without_traceback(self):
        self._nodes([ROW[:-1]])
        self._invalid()

    def test_evidence_header_order_hashes_counts_and_command(self):
        text = self._run(0)
        self.assertEqual([line for line in text.splitlines() if line.startswith('## ')],
                         ['## 证据头', '## 明细', '## 节点结论'])
        lines = text.split('## 明细')[0].splitlines()[1:]
        expected = ['被测提交', '运行', '事件', '运行结论', '比较基线', *(['JUnit']*5),
                    'ctest -N', '脚本提交', '命令', '生成时间']
        keys = [line.partition(':')[0] for line in lines if line.partition(':')[0] in set(expected)]
        self.assertEqual(keys, expected)
        self.assertIn('被测提交: ' + SHA, text)
        self.assertRegex(text, r'运行: .*47726912013')
        self.assertIn('事件: workflow_dispatch', text)
        self.assertIn(REFERENCE, text)
        for filename in FILES:
            line, = [line for line in lines if line.startswith('JUnit:') and filename in line]
            path = self.artifacts / filename
            self.assertIn(hashlib.sha256(path.read_bytes()).hexdigest(), line)
            count = 2 if filename == 'junit-highmem.xml' else 4 if filename == ROW[3] else 10 if filename == 'junit-rest.xml' else 1
            self.assertRegex(line, rf'(?<!\d){count}(?!\d)')
        listing, = [line for line in lines if line.startswith('ctest -N:')]
        self.assertIn(hashlib.sha256((self.artifacts / 'ctest-N.txt').read_bytes()).hexdigest(), listing)
        self.assertIn('Total Tests: 18', listing)
        command, = [line.removeprefix('命令: ') for line in lines if line.startswith('命令:')]
        parsed = shlex.split(command)
        for value in self._args():
            self.assertIn(value, parsed)
        self.assertTrue(any(Path(value).name == SCRIPT.name for value in parsed))
        self.assertRegex(text, r'生成时间: .*?(?:\+08:00|\+0800|Asia/Shanghai)')
        self.assertRegex(text, r'(?:耗时|墙钟|elapsed|wall)[^\n]*\d')

    def test_report_bytes_equal_stdout_and_no_other_writes(self):
        output = self.temp / 'report with spaces.txt'
        before = {p.relative_to(self.artifacts): p.read_bytes() for p in self.artifacts.iterdir()}
        result = self._cli([*self._args(), '--report', str(output)])
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(output.read_bytes(), result.stdout.encode('utf-8'))
        self.assertEqual({p.relative_to(self.artifacts): p.read_bytes() for p in self.artifacts.iterdir()}, before)

    def test_spaces_symlink_and_outside_repository_working_directory(self):
        link = self.temp / 'artifact symlink'
        link.symlink_to(self.artifacts, target_is_directory=True)
        args = self._args()
        args[1] = str(link)
        result = self._cli(args, cwd=self.temp)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self._verdict(result.stdout, 'PASS')

    def test_default_mapping_is_anchored_to_script_outside_cwd(self):
        result = self._cli(self._args(default=True), cwd=self.temp)
        self.assertEqual(result.returncode, 3, result.stdout + result.stderr)
        self.assertIn('真实板', result.stdout)

    def _in_process(self, git_effect, args=None):
        self.assertTrue(SCRIPT.is_file(), 'Missing feature: acceptance entry point')
        stdout, stderr = io.StringIO(), io.StringIO()
        with patch.object(sys, 'argv', [str(SCRIPT), *(self._args() if args is None else args)]), \
                patch('subprocess.run', side_effect=git_effect), \
                contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            try:
                runpy.run_path(str(SCRIPT), run_name='__main__')
                code = 0
            except SystemExit as error:
                code = error.code
        self.assertNotIn('Traceback', stderr.getvalue())
        return code, stdout.getvalue()

    def test_subprocess_only_runs_git_head_with_resolved_cwd_and_timeout(self):
        calls = []

        def git(args, **kwargs):
            calls.append((args, kwargs))
            self.assertEqual(list(args), ['git', 'rev-parse', 'HEAD'])
            self.assertEqual(Path(kwargs['cwd']), SCRIPT.parent.resolve())
            self.assertGreater(kwargs['timeout'], 0)
            self.assertLessEqual(kwargs['timeout'], 30)
            return subprocess.CompletedProcess(args, 0, SHA + '\n', '')

        code, text = self._in_process(git)
        self.assertEqual(code, 0, text)
        self.assertIn('脚本提交: ' + SHA, text)
        self.assertEqual(len(calls), 1)

    def test_git_unavailable_is_unknown_and_never_success(self):
        code, text = self._in_process(OSError('synthetic git unavailable'))
        self.assertEqual(code, 3, text)
        self.assertIn('脚本提交: unknown', text)

    def test_git_nonzero_is_unknown_and_never_success(self):
        code, text = self._in_process(subprocess.CalledProcessError(128, ['git', 'rev-parse', 'HEAD']))
        self.assertEqual(code, 3, text)
        self.assertIn('脚本提交: unknown', text)

    def test_junit_normalization_reuses_required_parser(self):
        link = self.temp / 'parser artifact symlink'
        link.symlink_to(self.artifacts, target_is_directory=True)
        args = self._args()
        args[1] = str(link)
        with patch('tools.vv.ctest_skip_audit.read_junit', wraps=read_junit) as reader:
            code, text = self._in_process(
                lambda args, **kwargs: subprocess.CompletedProcess(args, 0, SHA + '\n', ''), args)
        self.assertEqual(code, 0, text)
        paths = {Path(call.args[0]) for call in reader.call_args_list}
        self.assertEqual(paths, {(self.artifacts / filename).resolve() for filename in FILES})

    def test_default_mapping_covers_required_file_and_tier_provenance(self):
        module = self._module()
        self.assertTrue(DEFAULT_NODES.is_file(), 'Missing feature: default node mapping')
        rows = module.load_nodes(DEFAULT_NODES)
        ordinary = [row for row in rows if row['test_or_prefix'] not in
                    {'Q2 厚度三档（4/8/16）合格证据', '真实板端到端'}]
        expected = [
            ('N2', 'fvm_fvm_case_e2e', 'exact', 'junit-fvm-acceptance.xml', 'mandatory'),
            ('N7', 'solve_fvm_elastic_ksp_diagnostics-jacobi', 'exact', 'junit-rest.xml', 'informational'),
            ('N7', 'solve_fvm_elastic_ksp_option-state', 'exact', 'junit-rest.xml', 'informational'),
            ('N11', 'import_assembly_', 'prefix', 'junit-rest.xml', 'informational'),
            ('N4', 'solve_fvm_trace_map', 'exact', 'junit-mpi-unlabeled.xml', 'informational'),
            ('N4', 'solve_copper_trace_map', 'exact', 'junit-rest.xml', 'informational'),
            ('N4', 'solve_copper_trace_map_paths', 'exact', 'junit-mpi.xml', 'informational'),
            ('N4', 'tracemap_', 'prefix', 'junit-rest.xml', 'informational'),
            ('N14', 'solve_region_piece_union', 'exact', 'junit-highmem.xml', 'mandatory'),
            ('N14', 'solve_region_piece_union_fvm_baselines', 'exact', 'junit-highmem.xml', 'mandatory'),
            ('C13', 'f1130_uncut_cli_e2e', 'exact', 'junit-rest.xml', 'informational'),
            ('C13', 'odbcli_odbpp_cli_e2e', 'exact', 'junit-rest.xml', 'informational'),
            ('C13', 'vv_f1130_rehearsal_unit', 'exact', 'junit-rest.xml', 'informational'),
        ]
        self.assertEqual([tuple(row[key] for key in COLUMNS[:5]) for row in ordinary], expected)
        self.assertTrue(all(row['gate_source'] and row['reference'] for row in rows))

    def test_default_table_keeps_permanent_skips_even_for_passed_names(self):
        module = self._module()
        self.assertTrue(DEFAULT_NODES.is_file(), 'Missing feature: default node mapping')
        nodes = module.load_nodes(DEFAULT_NODES)
        permanent = [row for row in nodes if row['test_or_prefix'] in
                     {'Q2 厚度三档（4/8/16）合格证据', '真实板端到端'}]
        self.assertEqual(len(permanent), 2)
        cases = ''.join(f'<testcase name="{row["test_or_prefix"]}" status="run" time="1"/>' for row in permanent)
        # Supply the names in every known file so no editable row can turn them green.
        for filename in FILES:
            path = self.artifacts / filename
            path.write_text(path.read_text().replace('</testsuite>', cases + '</testsuite>'), encoding='utf-8')
        text = self._run(3, default=True)
        details = self._details(text)
        for name, reason in [('Q2 厚度三档（4/8/16）合格证据', '证据缺失（rulings/mac-highmem-1207.md 第 93 行）'),
                             ('真实板端到端', '本卡不读真实板数据')]:
            row, = [row for row in details if row[1] == name]
            self.assertEqual(row[9], 'SKIP')
            self.assertEqual('\t'.join(row[10:]), reason)
        help_result = self._cli(['--help'])
        self.assertEqual(help_result.returncode, 0)
        flags = set(re.findall(r'--[a-z][a-z-]*', help_result.stdout))
        self.assertEqual(flags, {'--help', '--artifacts', '--run-meta', '--ctest-n', '--job-log', '--nodes', '--report'})
        self._invalid([*self._args(default=True), '--force-pass'])

    def test_historical_reconstruction_node_outcomes_and_order(self):
        shutil.rmtree(self.artifacts)
        shutil.copytree(DATA / 'historical', self.artifacts)
        text = self._run(1, default=True)
        summary = text.split('## 节点结论', 1)[1]
        rows = [line.split('\t') for line in summary.splitlines() if line.split('\t')[0] in NODE_ORDER]
        self.assertEqual([row[0] for row in rows], NODE_ORDER)
        self.assertEqual([row[1] for row in rows], ['PASS', 'FAIL', 'FAIL', 'PASS', 'FAIL', 'FAIL', 'SKIP'])
        details = self._details(text)
        for node, expected in [('N2', (1, 0, 0)), ('N7', (0, 2, 0)), ('N11', (0, 2, 0)),
                               ('N4', (5, 0, 0)), ('N14', (1, 1, 0)), ('C13', (2, 1, 1)), ('真实板', (0, 0, 1))]:
            actual = tuple(sum(row[0] == node and row[9] == verdict for row in details) for verdict in ('PASS', 'FAIL', 'SKIP'))
            self.assertEqual(actual, expected, node)
            summary_row, = [row for row in rows if row[0] == node]
            # The brief does not freeze the wording of the count cell.
            counts = '\t'.join(summary_row[2:])
            if 'PASS/FAIL/SKIP' in counts:
                self.assertIn('/'.join(str(count) for count in expected), counts)
            else:
                for verdict, count in zip(('PASS', 'FAIL', 'SKIP'), expected):
                    self.assertRegex(counts, rf'(?:{verdict}\s*[:= ]\s*{count}\b|\b{count}\s+{verdict})')

    def test_run_ok_default_smoke_has_evidence_and_skip_conclusion(self):
        text = self._run(3, default=True, log=False)
        for key in ('被测提交', '运行', '事件', '运行结论', '比较基线', 'JUnit', 'ctest -N', '脚本提交', '命令', '生成时间'):
            self.assertIn(key + ':', text)
        self.assertEqual([line.split('\t')[1] for line in text.split('## 节点结论')[1].splitlines()
                          if line.split('\t')[0] in NODE_ORDER],
                         ['PASS', 'PASS', 'PASS', 'PASS', 'PASS', 'SKIP', 'SKIP'])


class ThermalOnlyMacWorkflowAcceptance(unittest.TestCase):
    REQUIRED = ('fvm_fvm_case_e2e', 'solve_fvm_thermal',
                'solve_fvm_thermal_cut', 'solve_fvm_thermal_np2')
    MECHANICS = ('solve_fvm_elastic', 'solve_fvm_bimetal', 'solve_fvm_elastic_np2')

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='thermal workflow ')
        self.addCleanup(temporary.cleanup)
        self.temp = Path(temporary.name)
        (self.temp / 'build').mkdir()
        workflow = yaml.safe_load((ROOT / '.github/workflows/mac-highmem.yml').read_text())
        self.steps = {step['name']: step for job in workflow['jobs'].values()
                      for step in job.get('steps', []) if 'name' in step}

    def python_step(self, name):
        # Execute the actual embedded assertion/discovery script, without any
        # runner setup, CTest execution, or reimplementation of its decisions.
        script = self.steps[name]['run']
        marker = "python3 - <<'PY'\n"
        self.assertEqual(script.count(marker), 1)
        return script.split(marker, 1)[1].split('\nPY', 1)[0]

    def junit(self, names, defect=None):
        root = ET.Element('testsuite')
        for name in names:
            ET.SubElement(root, 'testcase', name=name, time='1')
        if defect:
            ET.SubElement(root[0], defect)
        return ET.tostring(root, encoding='unicode')

    def assert_junit(self, xml):
        path = self.temp / 'build/junit-fvm-acceptance.xml'
        if xml is not None:
            path.write_text(xml)
        elif path.exists():
            path.unlink()
        return subprocess.run([sys.executable, '-c',
                               self.python_step('Assert FVM acceptance JUnit')],
                              cwd=self.temp, capture_output=True, text=True, timeout=10)

    def test_four_thermal_acceptance_cases_pass_actual_junit_assertion(self):
        result = self.assert_junit(self.junit(self.REQUIRED))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('FVM acceptance: 4 passed, Skipped=0', result.stdout)

    def test_actual_junit_assertion_rejects_invalid_or_nonexact_cases(self):
        invalid = {
            'missing': None, 'empty': '', 'malformed': '<testsuite>',
            'zero cases': self.junit(()),
            'fewer cases': self.junit(self.REQUIRED[:-1]),
            'duplicate replacing required': self.junit((*self.REQUIRED[:-1], self.REQUIRED[0])),
            'duplicate extra': self.junit((*self.REQUIRED, self.REQUIRED[0])),
            'extra mechanics': self.junit((*self.REQUIRED, *self.MECHANICS)),
            'extra unrelated': self.junit((*self.REQUIRED, 'unrelated')),
            'wrong name': self.junit((*self.REQUIRED[:-1], 'solve_fvm_elastic')),
        }
        for label, xml in invalid.items():
            with self.subTest(input=label):
                result = self.assert_junit(xml)
                self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertNotIn('FVM acceptance: 4 passed', result.stdout)

    def test_actual_junit_assertion_rejects_every_failure_element(self):
        for tag in ('skipped', 'failure', 'error'):
            with self.subTest(tag=tag):
                result = self.assert_junit(self.junit(self.REQUIRED, tag))
                self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                # Require the zero-defect guard itself, rather than accepting a
                # rejection caused by a wrong required-name set or case count.
                self.assertIn('zero skipped/failure/error', result.stderr)

    def test_mandatory_ctest_regex_selects_exactly_four_acceptance_names(self):
        tokens = shlex.split(self.steps['Test FVM acceptance (mandatory)']['run'])
        expression = tokens[tokens.index('-R') + 1]
        candidates = (*self.REQUIRED, *self.MECHANICS, 'unrelated',
                      'prefix_solve_fvm_thermal', 'solve_fvm_thermal_suffix')
        self.assertEqual({name for name in candidates if re.search(expression, name)},
                         set(self.REQUIRED))

    def test_partition_discovery_routes_mechanics_to_informational_steps(self):
        tests = [dict(name=name, command=['solver'], properties=[])
                 for name in (*self.REQUIRED, *self.MECHANICS)]
        for test in tests:
            if test['name'].endswith('_np2'):
                test['command'] = ['mpiexec', '-np', '2', 'solver']
        tests += [dict(name='labeled-mpi', command=['mpirun', '-n', '4', 'solver'],
                       properties=[dict(name='LABELS', value=['mpi'])]),
                  dict(name='highmem', command=['solver'],
                       properties=[dict(name='LABELS', value='highmem')])]
        (self.temp / 'mac-highmem-tests.json').write_text(json.dumps(dict(tests=tests)))
        envfile = self.temp / 'github-env'
        result = subprocess.run([sys.executable, '-c', self.python_step('Discover test partitions')],
                                cwd=self.temp, env=dict(os.environ, RUNNER_TEMP=str(self.temp),
                                                       GITHUB_ENV=str(envfile)),
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        values = dict(line.split('=', 1) for line in envfile.read_text().splitlines())
        self.assertEqual(values['N'], '2')
        unlabeled = {test['name'] for test in tests
                     if values['unlabeled_regex'] and
                     re.search(values['unlabeled_regex'], test['name'])}
        self.assertEqual(unlabeled, {'solve_fvm_elastic_np2'})
        rest = {test['name'] for test in tests
                if test['name'] not in {'labeled-mpi', 'highmem'} and
                not re.search(values['c_exclusion_regex'], test['name'])}
        self.assertEqual(rest, {'solve_fvm_elastic', 'solve_fvm_bimetal'})
        for name in self.REQUIRED:
            self.assertRegex(name, values['c_exclusion_regex'])
        for name in ('Test unlabeled MPI (b2, informational)', 'Test rest (c, informational)'):
            self.assertIs(self.steps[name]['continue-on-error'], True)

    def test_e2e_discovery_removes_only_the_two_mechanical_failure_methods(self):
        path = ROOT / 'tests/integration/fvm_case_e2e/test_fvm_case_e2e.py'
        tree = ast.parse(path.read_text())
        actual = {node.name for node in ast.walk(tree)
                  if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef))
                  and node.name.startswith('test_')}
        removed = {'test_solid_only_nonconvergence_preserves_library_reason_without_success',
                   'test_thermal_success_then_mechanical_failure_preserves_library_reason'}
        # Literal discovery inventory from brief baseline 681bbb01. No git or
        # previous checkout is needed to run this test after the implementation.
        before = set("""
            test_adapter_removes_thermal_only_placeholder
            test_board_import_preview_fvm_fem_gate_and_mpi
            test_both_internal_prefixes_and_ordinary_input_and_solve_errors
            test_conflicting_dirichlet_corners_use_library_area_weighting
            test_corrupt_duplicate_missing_or_invalid_energy_is_rejected
            test_curvature_sign_ignores_rigid_translation_and_tilt
            test_cut_elastic_matches_direct_library_in_both_output_modes
            test_cut_point_reconstruction_physical_volume_and_parallel_ownership
            test_demo_gate_original_fvm_hex_and_embedded_robin
            test_elastic_log_requires_one_rank_zero_level_one_strict_finite_record
            test_embedded_polygon_membership_includes_edges_and_excludes_box_notch
            test_every_mechanical_residual_point_requires_solver_and_field
            test_fem_public_inputs_match_prechange_snapshots
            test_fem_reference_errors_precede_malformed_physics
            test_fixed_layer_alias_matches_explicit_nonfirst_stack_indices
            test_fixed_support_maps_all_six_exterior_faces
            test_fraction_column_index_and_cut_merged_constituent_volume_weighting
            test_frozen_i14_fourteen_cases_including_embedded_top_and_bad_metadata
            test_fvm_cases_validate_against_case_schema
            test_fvm_ignores_fem_stabilization_retains_quadrature_and_constraints
            test_fvm_selection_orders_defaults_and_preconditioners
            test_invalid_physics_cannot_select_fvm_before_legacy_validation
            test_invalid_selection_diagnostics_through_public_cli
            test_layer_convection_matches_exterior_faces_including_embedded_and_split
            test_layer_fixed_temperatures_allow_roundoff_but_reject_conflicts
            test_merged_constituents_keep_parent_gid_and_subcell_ordinal
            test_mesh_preserves_regular_cut_merged_order_and_physical_faces
            test_nonconvergence_never_publishes_a_successful_step
            test_obsolete_embedded_rejection_uses_ordinary_input_error_mapping
            test_partition_local_connectivity_alignment
            test_pipeline_maps_opaque_i14_failures_after_thermal_success_without_mechanics_output
            test_prescribed_temperature_bilayer_matches_direct_library_and_fem_curvature
            test_problem_laminate_engineering_order_temperature_and_options
            test_problem_maps_all_sides_and_nonfirst_split_alias_by_stack_name
            test_repeat_run_directory_matches_fem_policy
            test_replay_json_rejects_empty_malformed_and_failed_command_output
            test_rigid321_fixed_bottom_and_fixed_nonfirst_layer_supports
            test_snapshot_json_file_rejects_empty_file
            test_snapshot_json_file_rejects_failed_command_with_valid_json
            test_snapshot_json_file_rejects_missing_file
            test_snapshot_json_file_rejects_trailing_data
            test_snapshot_json_file_rejects_truncated_prefix
            test_snapshot_json_file_rejects_whitespace_only_file
            test_solid_only_nonconvergence_preserves_library_reason_without_success
            test_solid_only_np1_np2_preserve_displacement_and_warpage
            test_solid_only_publishes_solved_elastic_log_residual_and_displacement
            test_solid_only_stop_is_acknowledged_once_without_successful_output
            test_stop_after_failed_mechanics_precedes_failure_publication
            test_stop_and_control_line_handling_collectively
            test_stop_queued_after_first_checkpoint_prevents_mechanics_publication
            test_temperature_source_rules_and_solid_uniform_output
            test_thermal_success_stop_checkpoints_precede_mechanical_success_and_failure
            test_thermal_success_then_mechanical_failure_preserves_library_reason
            test_top_result_validation_uses_i14_embedded_normal_and_height_predicate
            test_uniform_bimaterial_strip_matches_direct_library_and_fem_curvature
            test_uniform_expansion_reconstructs_interior_volume_and_boundary_area_weights
            test_uniform_mechanics_uses_temperature_rise_instead_of_absolute_temperature
            test_vertex_weights_deduplicate_merged_constituents_and_copied_coordinates
            test_volume_output_field_is_fvm_only
            test_wiener_nonzero_bottom_rise
            test_zero_energy_sources_and_layer_fixed_reactions
            test_zero_temperature_rise_has_zero_U_and_warpage_with_normal_methods
        """.split())
        self.assertEqual(before - actual, removed)
        self.assertEqual(actual - before, set())


if __name__ == '__main__':
    unittest.main()
