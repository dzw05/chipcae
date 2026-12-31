"""Synthetic geometry only; no real board or registration fixtures."""
import sys, unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from real_conversion import locate_report, signoff

class RealTests(unittest.TestCase):
    def test_inside(self):
        self.assertEqual(locate_report([[0,1,2]]*3,[.5,.5,.5],[0,0,0],[1,1,1],[7]*8,7),0)
    def test_face(self):
        with self.assertRaisesRegex(ValueError,'face'):
            locate_report([[0,1,2]]*3,[1,.5,.5],[0,0,0],[2,2,2],[7]*8,7)
    def test_outside(self):
        with self.assertRaises(ValueError):
            locate_report([[0,1,2]]*3,[1.5,.5,.5],[0,0,0],[1,1,1],[7]*8,7)
    def test_material(self):
        with self.assertRaisesRegex(ValueError,'silicon'):
            locate_report([[0,1,2]]*3,[.5,.5,.5],[0,0,0],[1,1,1],[0]*8,7)
    def test_pending(self):
        self.assertEqual(signoff('pending',None),('测点待签',False))
    def test_signed_requires_sha(self):
        with self.assertRaises(ValueError): signoff('signed',None)
if __name__=='__main__': unittest.main()
