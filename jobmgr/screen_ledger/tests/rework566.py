"""Regression paths for PR 566 MUST findings."""
import argparse
import copy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'fixtures'))
import generate

p = argparse.ArgumentParser()
p.add_argument('--subject', required=True)
p.add_argument('--output', type=Path, required=True)
p.add_argument('--case', required=True)
a = p.parse_args()
a.output.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=a.output) as root:
    child = subprocess.Popen([a.subject], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    def rpc(action, **kw):
        child.stdin.write(json.dumps(dict(action=action, **kw)) + '\n')
        child.stdin.flush()
        reply = json.loads(child.stdout.readline())
        assert 'adapter_error' not in reply, reply
        return reply
    def cmd(c):
        return rpc('handle', raw=json.dumps(c))
    try:
        controls = dict(root=root, test_executor=True, signed_fixture='independent-test-double')
        if a.case.startswith('seal'):
            controls['fault'] = dict(boundary='sealed-copy' if a.case == 'seal-first' else 'result-index',
                                     failure='process-death' if a.case == 'seal-first' else 'file-sync')
        rpc('open', **controls)
        original = generate.command()
        assert cmd(original)['status'] == 'accepted'
        if a.case == 'stage':
            rpc('close')
            # Exact disk state after link succeeds and before unlink executes.
            record = next((Path(root) / 'transactions').glob('*.json'))
            os.link(record, record.parent / '.stage-interrupted')
            assert record.stat().st_nlink == 2
            rpc('open', **controls)
            assert rpc('observe')['dispatches'] == 1
            assert record.stat().st_nlink == 1
        elif a.case.startswith('conflict'):
            bad = copy.deepcopy(original)
            if a.case == 'conflict-blocks':
                bad['case']['material_blocks'] = [{}]
            else:
                bad['case']['metrics'] = {}
            reply = cmd(bad)
            assert reply.get('code') == 'REQUEST_CONFLICT', reply
        else:
            rpc('poll', evidence='valid-start-and-confirmation')
            rpc('poll', evidence='drive-to-injection')
            assert rpc('observe')['test_fault_applied']
            rpc('close')
            rpc('open', root=root, recover_only=True)
            reply = rpc('poll', evidence='release-publication')
            assert reply.get('status') == 'completed', reply
            obs = rpc('observe')
            assert obs['published'] == 1 and obs['dispatches'] == 1, obs
        rpc('close')
        print(a.case, 'PASS')
    finally:
        child.stdin.close()
        assert child.wait(timeout=10) == 0
