"""Ephemeral synthetic keys only; no production credentials or audit contents."""
import copy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'src'))
from contracts import load_locks
import trust


class TrustTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.keys = {}
        for role in ('solver', 'verifier', 'outsider'):
            key = self.root/role
            subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', str(key)], check=True)
            self.keys[role] = key
        self.allowed = self.root/'allowed'
        self.write_roots()
        self.pin = patch.object(trust, 'ALLOWED_SIGNERS_SHA256', hashlib.sha256(self.allowed.read_bytes()).hexdigest())
        self.pin.start()
        self.addCleanup(self.pin.stop)
        self.adapter = trust.SSHTrustVerifier(self.allowed)
        raw = json.dumps(dict(schema='screen-checks/1', capability_version='test/1', checks=[
            dict(check_id='synthetic', scope='test', component='all', method='test-method/1')]))
        self.request = dict(raw_json=raw, sha256=hashlib.sha256(raw.encode()).hexdigest(),
                            method='test-method/1', capability_version='test/1')
        message = trust.signed_message(self.request['method'], self.request['capability_version'], self.request['sha256'])
        self.entry = {k: self.request[k] for k in ('method', 'capability_version', 'sha256')}
        self.entry['signatures'] = [self.sign(role, message) for role in ('solver', 'verifier')]
        self.request['signatures'] = [self.entry]

    def write_roots(self, same=False):
        self.allowed.write_text(''.join(role+' '+self.keys['solver' if same else role].with_suffix('.pub').read_text()
                                       for role in ('solver', 'verifier')))
        # Strip ssh-keygen's comment: production adapter accepts the closed three-column format.
        self.allowed.write_text(''.join(' '.join(line.split()[:3])+'\n' for line in self.allowed.read_text().splitlines()))

    def sign(self, role, message, namespace=trust.NAMESPACE, key_role=None):
        process = subprocess.run(['ssh-keygen', '-Y', 'sign', '-f', str(self.keys[key_role or role]),
                                  '-n', namespace], input=message, capture_output=True, check=True)
        return dict(identity=role, role=role, signature=process.stdout.decode())

    def reject(self, code):
        result = load_locks(self.request, self.adapter)
        self.assertEqual(result['status'], 'UNVERIFIED')
        self.assertEqual(result['code'], code)
        self.assertFalse(result['eligible'])
        self.assertFalse(result['dispatch'])

    def test_positive(self):
        result = load_locks(self.request, self.adapter)
        self.assertEqual(result['status'], 'SIGNED')
        self.assertFalse(result['eligible'])
        self.assertFalse(result['dispatch'])

    def test_01_missing_signature(self):
        self.entry['signatures'] = []
        self.reject('UNSUPPORTED')

    def test_02_single_signature(self):
        self.entry['signatures'].pop()
        self.reject('UNSUPPORTED')

    def test_03_same_key_or_identity(self):
        self.write_roots(same=True)
        with patch.object(trust, 'ALLOWED_SIGNERS_SHA256', hashlib.sha256(self.allowed.read_bytes()).hexdigest()):
            msg = trust.signed_message('test-method/1', 'test/1', self.request['sha256'])
            self.entry['signatures'][1] = self.sign('verifier', msg, key_role='solver')
            self.reject('UNSUPPORTED')
        self.write_roots()
        self.entry['signatures'] = [self.entry['signatures'][0]]*2
        self.reject('UNSUPPORTED')

    def test_04_unknown_identity(self):
        self.entry['signatures'][1]['identity'] = 'outsider'
        self.reject('UNSUPPORTED')

    def test_05_wrong_role(self):
        self.entry['signatures'][1]['role'] = 'solver'
        self.reject('UNSUPPORTED')

    def test_06_digest_and_raw_bytes(self):
        self.entry['sha256'] = '0'*64
        self.reject('INTEGRITY_FAILED')
        self.entry['sha256'] = self.request['sha256']
        self.request['raw_json'] += ' '
        self.reject('INTEGRITY_FAILED')
        self.request['sha256'] = hashlib.sha256(self.request['raw_json'].encode()).hexdigest()
        self.entry['sha256'] = self.request['sha256']
        self.reject('INTEGRITY_FAILED')  # Old signatures cannot sign the new digest.

    def test_07_method(self):
        self.request['method'] = 'other/1'
        self.reject('INTEGRITY_FAILED')

    def test_08_version(self):
        self.request['capability_version'] = 'other/1'
        self.reject('INTEGRITY_FAILED')

    def test_09_tampered_list(self):
        self.allowed.write_bytes(self.allowed.read_bytes()+b'\n')
        self.reject('INTEGRITY_FAILED')

    def test_10_verifier_error(self):
        with patch.object(self.adapter, 'verify', side_effect=RuntimeError('unavailable')):
            self.reject('INTEGRITY_FAILED')

    def test_11_truncated_signature(self):
        self.entry['signatures'][0]['signature'] = 'broken'
        self.reject('INTEGRITY_FAILED')

    def test_12_namespace(self):
        msg = trust.signed_message('test-method/1', 'test/1', self.request['sha256'])
        self.entry['signatures'][0] = self.sign('solver', msg, namespace='wrong')
        self.reject('INTEGRITY_FAILED')

    def test_13_no_trust_and_json_claims(self):
        for claim in (False, True):
            self.request.update(signed=claim, eligible=True, status='SIGNED', verified=True)
            result = load_locks(self.request)
            self.assertEqual(result['status'], 'UNVERIFIED')
            self.assertFalse(result['eligible'])
            self.assertFalse(result['dispatch'])

    def test_missing_key(self):
        del self.entry['sha256']
        self.reject('INPUT_INVALID')

    def test_duplicate_index(self):
        self.request['signatures'].append(copy.deepcopy(self.entry))
        self.reject('INTEGRITY_FAILED')

    def test_production_empty(self):
        self.assertEqual(trust.PRODUCTION_ALLOWED_SIGNERS.read_bytes(), b'')
        self.assertEqual(load_locks(self.request, trust.SSHTrustVerifier())['status'], 'UNVERIFIED')


if __name__ == '__main__':
    unittest.main()
