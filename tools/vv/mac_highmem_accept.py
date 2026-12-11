# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 Zhiwei Duan
"""Read downloaded Mac evidence and judge node requirements without running tests.

Row identities are (node, test_or_prefix, match, junit_file); duplicates are errors.
The two reserved evidence identities below are permanently SKIP, even if a JUnit
file contains a testcase with that name. Prefix details retain their TSV fields;
actual_name identifies each expanded record internally.
"""

from __future__ import annotations

import argparse
from datetime import datetime, timedelta, timezone
import hashlib
import json
import math
from pathlib import Path
import re
import shlex
import subprocess
import sys
import time
from xml.etree import ElementTree as ET

SCRIPT = Path(__file__).resolve()
ROOT = SCRIPT.parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.vv.ctest_skip_audit import read_junit

COLUMNS = ('node', 'test_or_prefix', 'match', 'junit_file', 'tier', 'gate_source', 'reference')
FILES = ('junit-highmem.xml', 'junit-fvm-acceptance.xml', 'junit-mpi.xml',
         'junit-mpi-unlabeled.xml', 'junit-rest.xml')
NODE_ORDER = ('N2', 'N7', 'N11', 'N4', 'N14', 'C13', '真实板')
PERMANENT = {
    ('C13', 'Q2 厚度三档（4/8/16）合格证据'): '证据缺失（rulings/mac-highmem-1207.md 第 93 行）',
    ('真实板', '真实板端到端'): '本卡不读真实板数据',
}
BASELINE = re.compile(r'PieceUnion main reference: base=([0-9a-f]{40}); method=(.*?); tested=([0-9a-f]{40})')


def load_nodes(tsv):
    """Return ordered seven-column dictionaries, rejecting duplicate identities."""
    path = Path(tsv).resolve()
    rows, seen = [], set()
    for number, line in enumerate(path.read_text(encoding='utf-8').splitlines(), 1):
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        fields = line.split('\t')
        if len(fields) != len(COLUMNS) or any(not field.strip() for field in fields):
            raise ValueError(f'TSV {path}:{number}: expected seven nonempty fields')
        row = dict(zip(COLUMNS, fields))
        for key, allowed in (('node', NODE_ORDER), ('match', ('exact', 'prefix')),
                             ('junit_file', FILES), ('tier', ('mandatory', 'informational'))):
            if row[key] not in allowed:
                raise ValueError(f'TSV {path}:{number}: invalid {key}: {row[key]!r}')
        identity = tuple(row[key] for key in COLUMNS[:4])
        if identity in seen:
            raise ValueError(f'TSV {path}:{number}: duplicate row identity {identity!r}')
        seen.add(identity)
        rows.append(row)
    if not rows:
        raise ValueError(f'TSV {path}: no requirements')
    return rows


def _aggregate(counts):
    return 'FAIL' if counts['FAIL'] else 'SKIP' if counts['SKIP'] else 'PASS'


def judge(nodes, junit_by_file, ctest_n_names):
    """Judge designated normalized records only; None explicitly means missing file."""
    details = []
    for row in nodes:
        tests = junit_by_file.get(row['junit_file'])
        prefix = row['match'] == 'prefix'
        required = row['test_or_prefix']
        permanent = PERMANENT.get((row['node'], required))
        names = (sorted(name for name in (tests or {}) if name.startswith(required))
                 if prefix and not permanent else [required])
        registered = not prefix or any(name.startswith(required) for name in (ctest_n_names or ()))
        for name in names or [required]:
            case = (tests or {}).get(name)
            status = case['status'] if case else 'Missing'
            reason = ''
            if permanent:
                status, reason = 'Missing', permanent
            elif tests is None:
                reason = 'JUnit 文件缺失'
            elif not names:
                reason = '前缀展开为空'
            # Missing registration prevents PASS, but cannot hide a known failure.
            elif not registered and status != 'Failed':
                reason = 'ctest -N 无匹配前缀'
            elif case is None:
                reason = '测试名缺失'
            elif status in ('Skipped', 'NotRun'):
                reason = case.get('reason') or status
            verdict = 'SKIP' if reason else {'Passed': 'PASS', 'Failed': 'FAIL'}.get(status, 'SKIP')
            details.append({**row, 'actual_name': name, 'status': status,
                            'time_s': case.get('elapsed_seconds') if case else None,
                            'verdict': verdict, 'reason': reason or (status if verdict == 'SKIP' else '')})
    summaries = []
    for node in NODE_ORDER:
        entries = [detail for detail in details if detail['node'] == node]
        if entries:
            counts = {verdict: sum(entry['verdict'] == verdict for entry in entries)
                      for verdict in ('PASS', 'FAIL', 'SKIP')}
            summaries.append({'node': node, 'counts': counts, 'verdict': _aggregate(counts)})
    return {'details': details, 'nodes': summaries, 'evidence': [], 'gaps': []}


def _exit_code(report):
    verdicts = {detail['verdict'] for detail in report['details']}
    return 1 if 'FAIL' in verdicts else 3 if 'SKIP' in verdicts or report['gaps'] else 0


def _cell(value):
    return str(value).replace('\t', ' ').replace('\r', ' ').replace('\n', ' ')


def render(report):
    """Return the complete UTF-8 report, including its final newline."""
    lines = ['## 证据头']
    lines.extend(f'{key}: {value}' for key, value in report['evidence'])
    lines.extend(['', '## 明细', '\t'.join((*COLUMNS, 'status', 'time_s', 'verdict'))])
    for detail in report['details']:
        elapsed = detail['time_s']
        cells = [detail[key] for key in COLUMNS] + [detail['status'],
                 '未提供' if elapsed is None else elapsed, detail['verdict']]
        if detail['verdict'] == 'SKIP':
            cells.append(detail['reason'])
        lines.append('\t'.join(_cell(cell) for cell in cells))
    lines.extend(['', '## 节点结论'])
    for node in report['nodes']:
        counts = node['counts']
        lines.append(f"{node['node']}\t{node['verdict']}\t项数 {sum(counts.values())} "
                     'PASS/FAIL/SKIP ' + '/'.join(str(counts[v]) for v in ('PASS', 'FAIL', 'SKIP')))
    code = _exit_code(report)
    lines.append(f"总结论: { {0: 'PASS', 1: 'FAIL', 3: 'SKIP'}[code]} 退出码={code}")
    return '\n'.join(lines) + '\n'


def _metadata(path, gaps):
    data = json.loads(path.read_text(encoding='utf-8'))
    if not isinstance(data, dict):
        raise ValueError('run metadata: expected JSON object')
    if type(data.get('databaseId')) is not int:
        raise ValueError('run metadata: databaseId must be an integer')
    if not isinstance(data.get('headSha'), str) or not re.fullmatch(r'[0-9a-fA-F]{40}', data['headSha']):
        raise ValueError('run metadata: headSha must contain 40 hexadecimal digits')
    for key in ('event', 'conclusion'):
        if not isinstance(data.get(key), str):
            raise ValueError(f'run metadata: {key} must be a string')
    for key in ('url', 'createdAt', 'updatedAt', 'status'):
        if key not in data:
            data[key] = '未提供'
            gaps.append(f'{key} 未提供')
        elif not isinstance(data[key], str):
            raise ValueError(f'run metadata: {key} must be a string')
    return data


def _junit(path):
    """Reuse status normalization; supplement only time, taking the final value.

    read_junit exposes elapsed_seconds only for Skipped. This time-only XML
    traversal never interprets status, nesting, skipped/failure tags or warnings.
    """
    raw = path.read_bytes()
    tests, warnings = read_junit(path)
    for case in ET.fromstring(raw).iter('testcase'):
        try:
            elapsed = float(case.get('time', ''))
            if not math.isfinite(elapsed) or elapsed < 0:
                elapsed = None
        except ValueError:
            elapsed = None
        tests[case.get('name')]['elapsed_seconds'] = elapsed
    return tests, hashlib.sha256(raw).hexdigest(), warnings


def _listing(path):
    raw = path.read_bytes()
    names, totals = [], []
    for line in raw.decode('utf-8').splitlines():
        entry = re.fullmatch(r'\s*Test\s+#\d+:\s+(\S+)\s*', line)
        total = re.fullmatch(r'Total Tests:\s*(\d+)\s*', line)
        if entry:
            names.append(entry[1])
        if total:
            totals.append(int(total[1]))
    if len(totals) != 1 or totals[0] != len(names):
        raise ValueError(f'ctest -N {path}: missing/ambiguous Total Tests or entry count mismatch')
    return set(names), f'{path} sha256={hashlib.sha256(raw).hexdigest()} Total Tests: {totals[0]}'


def _baseline(path, gaps):
    matches = []
    if path:
        for line in path.read_text(encoding='utf-8').splitlines():
            match = BASELINE.search(line)
            if match:
                matches.append(match[0])
    if len(set(matches)) > 1:
        raise ValueError('job-log: conflicting PieceUnion main reference lines')
    if not matches:
        gaps.append('PieceUnion 比较基线未提供')
        return 'SKIP（未提供 PieceUnion main reference）'
    return f'{matches[0]} （出现 {len(matches)} 次）'


def _head(gaps):
    try:
        result = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=SCRIPT.parent,
                                capture_output=True, text=True, check=True, timeout=10)
        sha = result.stdout.strip()
        if result.returncode != 0 or not re.fullmatch(r'[0-9a-fA-F]{40}', sha):
            raise ValueError('invalid Git HEAD')
        return sha
    except (OSError, subprocess.SubprocessError, ValueError):
        gaps.append('脚本提交 unknown')
        return 'unknown'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--artifacts', required=True, type=Path)
    parser.add_argument('--run-meta', required=True, type=Path)
    parser.add_argument('--ctest-n', type=Path)
    parser.add_argument('--job-log', type=Path)
    parser.add_argument('--nodes', type=Path, default=ROOT / 'tests/vv/mac_highmem_nodes.tsv')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args(argv)
    started = time.perf_counter()
    try:
        paths = {key: value.resolve() if value else None for key, value in vars(args).items()}
        if not paths['artifacts'].is_dir():
            raise ValueError(f"artifacts: not a directory: {paths['artifacts']}")
        nodes = load_nodes(paths['nodes'])
        gaps, evidence, records = [], [], {}
        meta = _metadata(paths['run_meta'], gaps)
        evidence.extend([('被测提交', meta['headSha']),
                         ('运行', f"{meta['databaseId']} url={meta['url']} status={meta['status']} "
                                  f"createdAt={meta['createdAt']} updatedAt={meta['updatedAt']}"),
                         ('事件', meta['event']), ('运行结论', meta['conclusion']),
                         ('比较基线', _baseline(paths['job_log'], gaps))])
        for filename in FILES:
            path = (paths['artifacts'] / filename).resolve()
            if not path.exists():
                records[filename] = None
                gaps.append(f'{filename} 缺失')
                evidence.append(('JUnit', f'{filename} SKIP（文件缺失）'))
            else:
                tests, digest, warnings = _junit(path)
                records[filename] = tests
                evidence.append(('JUnit', f'{filename} sha256={digest} 测试项数={len(tests)}'
                                 + (f" warnings={'; '.join(_cell(w) for w in warnings)}" if warnings else '')))
        names, listing = _listing(paths['ctest_n']) if paths['ctest_n'] else (None, '未提供')
        if names is None:
            gaps.append('ctest -N 未提供')
        evidence.extend([('ctest -N', listing), ('脚本提交', _head(gaps)),
                         ('命令', shlex.join([sys.executable, str(SCRIPT),
                                            *(sys.argv[1:] if argv is None else argv)]))])
        report = judge(nodes, records, names)
        elapsed = time.perf_counter() - started
        gap_text = ' 证据缺失=SKIP: ' + '; '.join(gaps) if gaps else ''
        evidence.append(('生成时间', datetime.now(timezone(timedelta(hours=8), 'Asia/Shanghai')).isoformat()
                         + f' 读取与判定墙钟耗时={elapsed:.6f}s' + gap_text))
        report.update(evidence=evidence, gaps=gaps)
        output = render(report)
        if paths['report']:
            paths['report'].write_bytes(output.encode('utf-8'))
        sys.stdout.write(output)
        return _exit_code(report)
    except (OSError, ValueError, ET.ParseError) as error:
        print(f'mac_highmem_accept: {error}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
