import sys
import unittest
import math
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'tools'))
from via_contact import contact

class Contact(unittest.TestCase):
    def endpoint(self, disks=None):
        return dict(layer='TOP',identity_status='PASS_IDENTITY_ONLY',errors=[],
                    primitives=[dict(disk=d) for d in (disks or [(0,0,1)])])
    def run_contact(self, endpoint=None, layer='TOP', shared=False):
        return contact(endpoint or self.endpoint(),dict(center_um=[0,0],diameter_um=1000,wall_um=100),layer,shared)
    def test_contact(self):
        r=self.run_contact()
        self.assertEqual(r['status'],'PASS_ANALYTIC_CONTACT')
        self.assertAlmostEqual(r['contact_area'],math.pi*(.5**2-.4**2))
    def test_disconnected(self):
        self.assertEqual(self.run_contact(self.endpoint([(3,0,1)]))['status'],'FAIL')
    def test_wrong_layer(self):
        self.assertEqual(self.run_contact(layer='BOTTOM')['status'],'FAIL')
    def test_shared_endpoint(self):
        self.assertEqual(self.run_contact(shared=True)['status'],'FAIL')
    def test_duplicate_union(self):
        self.assertAlmostEqual(self.run_contact()['contact_area'],self.run_contact(self.endpoint([(0,0,1)]*2))['contact_area'])
    def test_missing_wall(self):
        self.assertEqual(contact(self.endpoint(),None,'TOP')['status'],'BLOCKED')
    def test_inside_void(self):
        self.assertEqual(self.run_contact(self.endpoint([(0,0,.1)]))['status'],'FAIL')

if __name__=='__main__': unittest.main()
