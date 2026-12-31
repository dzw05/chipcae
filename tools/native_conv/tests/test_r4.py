"""Synthetic signed registration texts only."""
import hashlib
import sys
import tempfile
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from real_conversion import signed_candidate

class SignedTests(unittest.TestCase):
    def attempt(self, result='PASS', x='0.125', bad_sha=False, missing=False):
        with tempfile.TemporaryDirectory() as root:
            r=Path(root); candidate=r/'c.md'; sign=r/'s.md'
            candidate.write_text('| C01 | u | v | 0.125 | -0.25 | 0.375 |\n')
            sha=lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
            digest=sha(candidate)
            sign.write_text(f'RESULT: {result}（C01：x={x}，y=-0.25，z=0.375 m）\n'+digest)
            return signed_candidate(candidate,digest, None if missing else sign,
                                    '0'*64 if bad_sha else sha(sign))
    def test_pass(self): self.assertEqual(self.attempt(),[.125,-.25,.375])
    def test_fail(self):
        with self.assertRaises(ValueError): self.attempt(result='FAIL')
    def test_mismatch(self):
        with self.assertRaises(ValueError): self.attempt(x='0.126')
    def test_sha(self):
        with self.assertRaises(ValueError): self.attempt(bad_sha=True)
    def test_missing_signoff(self):
        with self.assertRaises(ValueError): self.attempt(missing=True)
if __name__=='__main__': unittest.main()
