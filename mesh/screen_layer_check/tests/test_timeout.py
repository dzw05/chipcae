"""A timed-out case must preserve evidence and not truncate the manifest."""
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


def run(command, **kwargs):
    if len(command) == 1:
        return subprocess.CompletedProcess(command, 0, '', '')
    request = json.loads(Path(command[1]).read_text())
    seen.append(request['case_id'])
    if len(seen) == 1:
        raise subprocess.TimeoutExpired(command, 5, output=b'partial output', stderr=b'partial error')
    row = next((row for row in rows if row['case_id'] == request['case_id']), None)
    if row is None:
        return subprocess.CompletedProcess(command, 0, '{}', '')
    report = dict(implementation=[dict(case_id=row['case_id'], expected=None,
        actual=row['expected'], status='UNVERIFIED',
        execution_status='REJECTED' if row['reject'] else 'SUCCESS',
        missing_reason='independent mock result')],
        engineering=dict(status='UNVERIFIED', eligible=False, missing_reason='synthetic'))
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
    assert results[0]['status'] == 'FAIL'
    assert all(result['status'] == 'PASS' for result in results[1:len(rows)])
    assert 'timeout' in results[0]['missing_reason']
    assert results[0]['exit_code'] is None
    assert (Path(directory) / '000.stdout').read_text() == 'partial output'
    assert (Path(directory) / '000.stderr').read_text() == 'partial error'
