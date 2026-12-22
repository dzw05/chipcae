"""Malformed JSON reports must fail locally and preserve the complete manifest."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('aggregate', Path(__file__).with_name('aggregate.py'))
aggregate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(aggregate)
fixtures = Path(__file__).resolve().parents[1] / 'fixtures'
rows = json.loads((fixtures / 'acceptance.json').read_text())
seen = []
missing_execution_status = False


def run(command, **kwargs):
    if len(command) == 1:
        return subprocess.CompletedProcess(command, 0, '', '')
    request = json.loads(Path(command[1]).read_text())
    seen.append(request['case_id'])
    malformed = ['null', '[]', '{"engineering":null,"implementation":[]}',
                 '{"engineering":[],"implementation":[]}',
                 '{"engineering":{"status":"UNVERIFIED","eligible":false,"missing_reason":"synthetic"},"implementation":[null]}']
    if not missing_execution_status and len(seen) <= len(malformed):
        return subprocess.CompletedProcess(command, 0, malformed[len(seen)-1], '')
    row = next((row for row in rows if row['case_id'] == request['case_id']), None)
    if row is None:
        return subprocess.CompletedProcess(command, 0, '{}', '')
    report = dict(implementation=[dict(case_id=row['case_id'], expected=None,
        actual=row['expected'], status='UNVERIFIED',
        execution_status='REJECTED' if row['reject'] else 'SUCCESS',
        missing_reason='independent mock result')],
        engineering=dict(status='UNVERIFIED', eligible=False, missing_reason='synthetic'))
    if missing_execution_status and len(seen) == 1:
        del report['implementation'][0]['execution_status']
    return subprocess.CompletedProcess(command, int(row['reject']), json.dumps(report), '')


with tempfile.TemporaryDirectory() as directory:
    with patch.object(sys, 'argv', ['aggregate.py', 'driver', str(fixtures), directory, 'topology']), \
            patch.object(aggregate.subprocess, 'run', side_effect=run), \
            contextlib.redirect_stdout(io.StringIO()):
        assert aggregate.main() == 1
    report = json.loads((Path(directory) / 'report.json').read_text())
    results = report['implementation']
    assert len(results) == len(seen) and len(seen) >= len(rows)
    assert seen[:len(rows)] == [row['case_id'] for row in rows]
    assert all(result['status'] == 'FAIL' for result in results[:5])
    assert all(result['missing_reason'] for result in results[:5])
    assert all(result['status'] == 'PASS' for result in results[5:len(rows)])
    assert (Path(directory) / '000.stdout').read_text() == 'null'
    assert len({result['case_id'] for result in results}) == len(results)

# A missing execution status must become a per-case failure, then continue the manifest.
missing_execution_status = True
seen.clear()
with tempfile.TemporaryDirectory() as directory:
    with patch.object(sys, 'argv', ['aggregate.py', 'driver', str(fixtures), directory, 'topology']), \
            patch.object(aggregate.subprocess, 'run', side_effect=run), \
            contextlib.redirect_stdout(io.StringIO()):
        assert aggregate.main() == 1
    results = json.loads((Path(directory) / 'report.json').read_text())['implementation']
    assert len(results) == len(seen) and len(seen) >= len(rows)
    assert seen[:len(rows)] == [row['case_id'] for row in rows]
    assert results[0]['status'] == 'FAIL'
    assert results[0]['missing_reason'] == 'missing report field execution_status'
    assert all(result['status'] == 'PASS' for result in results[1:len(rows)])
    assert len({result['case_id'] for result in results}) == len(results)
