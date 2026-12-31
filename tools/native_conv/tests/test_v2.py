"""Synthetic v2: independent golden tokens and fail-closed field mutations."""
import copy
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MESH = 'chipcae.mapped-problem/1 scalar 1 1 1 0 1 0 1 0 1 1 1 1 1 0 0 0'

def fixture():
    return dict(schema='chipcae.thermal-conditions/1', profile='synthetic',
        bodies=[dict(id='body-explicit', lo_m=[0,0,0], hi_m=[1,1,1])],
        boundaries=[dict(kind='fixed', temperature_K=290)] + [dict(kind='adiabatic')]*4 +
                   [dict(kind='convective', ambient_K=301, h_W_m2K=7)],
        sources=[dict(source_id='volume-explicit', target_die_id='die-explicit', lo_m=[0,0,0], hi_m=[1,1,1], watts=18)],
        surface_sources=[dict(source_id='surface-explicit', target_die_id='die-explicit', face='zmin', lo_m=[0,0,0], hi_m=[1,1,0], watts=30)],
        dies=[dict(id='die-explicit', body_id='body-explicit', lo=[0,0,0], hi=[1,1,1], report_cell=0)])

class V2Tests(unittest.TestCase):
    def convert(self, data):
        t = tempfile.TemporaryDirectory(); self.addCleanup(t.cleanup)
        r = Path(t.name)
        (r/'mapped').write_text(MESH); (r/'conditions').write_text(json.dumps(data))
        p = subprocess.run([sys.executable, str(ROOT/'native_conv.py'), '--version','2', '--mapped',str(r/'mapped'), '--conditions',str(r/'conditions'), '--out',str(r/'input.native')], capture_output=True,text=True)
        return p,r

    def test_v2_golden(self):
        p,r = self.convert(fixture()); self.assertEqual(p.returncode,0,p.stderr)
        self.assertEqual((r/'input.native').read_text(), 'chipcae.native-input/2 1 1 1 0 1 0 1 0 1 scalar 1 1 1 1 0 0 0 explicit6 xmin fixed 290 xmax adiabatic ymin adiabatic ymax adiabatic zmin adiabatic zmax convective 301 7 1 volume-explicit die-explicit 0 0 0 1 1 1 18 1 surface-explicit die-explicit zmin 0 0 0 1 1 0 30 1 die-explicit 0 0 0 1 1 1 0')
        self.assertTrue(json.loads((r/'mapping-report.json').read_text())['consumable_native'])

    def test_non_object_conditions(self):
        for data in ([], None, 42, 'x'):
            with self.subTest(data=data):
                p,r = self.convert(data)
                self.assertEqual(p.returncode,2,p.stderr)
                self.assertFalse((r/'input.native').exists())
                self.assertFalse((r/'mapping-report.json').exists())

    def test_required_fields_unknown_and_missing(self):
        for group, keys in [('bodies',['id','lo_m','hi_m']), ('dies',['id','body_id','lo','hi','report_cell']), ('sources',['source_id','target_die_id','lo_m','hi_m','watts']), ('surface_sources',['source_id','target_die_id','face','lo_m','hi_m','watts']), ('boundaries',['temperature_K'])]:
            for key in keys:
                for missing in (False,True):
                    d=fixture()
                    if missing: del d[group][0][key]
                    else: d[group][0][key]='UNKNOWN'
                    with self.subTest(group=group,key=key,missing=missing):
                        p,r=self.convert(d); self.assertEqual(p.returncode,2); self.assertIn(key,p.stderr)
                        self.assertFalse((r/'input.native').exists())

    def test_identity_and_geometry_rejections(self):
        changes=[('surface_sources','source_id','volume-explicit'), ('sources','target_die_id','absent'), ('dies','body_id','absent'), ('dies','report_cell',1), ('surface_sources','face','-z'), ('surface_sources','hi_m',[2,1,0]), ('boundaries','kind','robin')]
        for group,key,value in changes:
            d=fixture(); d[group][0][key]=value
            p,r=self.convert(d); self.assertEqual(p.returncode,2,p.stderr); self.assertIn(key,p.stderr); self.assertFalse((r/'input.native').exists())
        d=fixture(); d['profile']='rb1_first_run'
        p,r=self.convert(d); self.assertEqual(p.returncode,2); self.assertIn('profile',p.stderr)

if __name__=='__main__': unittest.main()
