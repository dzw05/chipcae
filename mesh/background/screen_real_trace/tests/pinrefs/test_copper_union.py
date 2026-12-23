import math
import tempfile
from pathlib import Path
import sys
import unittest
import xml.etree.ElementTree as ET
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from copper_union import decode_circle, union_area
from endpoint_copper import audit_copper


class Union(unittest.TestCase):
    def close(self, actual, expected):
        self.assertTrue(math.isclose(actual, expected, rel_tol=1e-12, abs_tol=1e-10),
                        (actual, expected))

    def test_coincident(self):
        self.close(union_area([(0, 0, 1)] * 2), math.pi)

    def test_partial(self):
        lens = 2 * math.pi / 3 - math.sqrt(3) / 2
        self.close(union_area([(0, 0, 1), (1, 0, 1)]), 2*math.pi-lens)

    def test_disjoint(self):
        self.close(union_area([(0, 0, 1), (3, 0, 1)]), 2*math.pi)

    def test_contained_and_tangent(self):
        self.close(union_area([(0, 0, 2), (1, 0, 1)]), 4*math.pi)
        self.close(union_area([(0, 0, 1), (2, 0, 1)]), 2*math.pi)

    def test_three_and_duplicate(self):
        shapes = [(0, 0, 1), (1, 0, 1), (.5, .5, .7)]
        self.close(union_area(shapes), union_area(shapes + shapes))
        self.close(union_area(shapes), union_area(list(reversed(shapes))))

    def test_decode(self):
        self.assertEqual(decode_circle(ET.fromstring('<EntryStandard><Circle diameter="2"/></EntryStandard>'),
                                       {'x': '1', 'y': '2'}), (1., 2., 1.))

    def test_endpoint_report(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'board.xml'
            path.write_text('<IPC><DictionaryStandard units="MM"><EntryStandard id="P"><Circle diameter="2"/></EntryStandard></DictionaryStandard></IPC>')
            hole = dict(net='N', padstack='PS', x='0', y='0')
            pads = [dict(net='N', padstack='PS', layer='TOP', byte=i,
                         transform=[], set_transform=[], primitives=[dict(id='P', byte=10+i)])
                    for i in (1, 2)]
            ledger = [dict(hole=hole, hole_line=1, hole_byte=1, errors=[],
                           endpoint_layers=['TOP'], candidates=pads, identity_status='PASS_IDENTITY_ONLY')]
            report = audit_copper(path, ledger, [], directory)
            self.assertEqual(report['exceptions'], 0)
            self.close(report['layers']['TOP']['union_area'], math.pi)
            self.close(report['layers']['TOP']['area_sum'], 2*math.pi)
            path.write_text('<IPC><Component><Xform rotation="90"/></Component><DictionaryStandard units="MM"><EntryStandard id="P"><Circle diameter="2"/></EntryStandard></DictionaryStandard></IPC>')
            pads[1]['padstack'] = 'OVERLAY'
            report = audit_copper(path, ledger, [], directory)
            self.assertEqual(report['exceptions'], 0)
            self.close(report['layers']['TOP']['union_area'], math.pi)
            pads[1]['net'] = 'WRONG'
            report = audit_copper(path, ledger, [], directory)
            self.assertEqual(report['exceptions'], 1)
            pads[1]['net'] = 'N'
            path.write_text('<IPC><DictionaryStandard><EntryStandard id="P"><Circle diameter="2"/></EntryStandard></DictionaryStandard><LayerFeature layerRef="TOP"><Xform rotation="90"/></LayerFeature></IPC>')
            report = audit_copper(path, ledger, [], directory)
            self.assertEqual(report['exceptions'], 1)

    def test_reject(self):
        for diameter in ('0', '-1', 'nan', 'inf'):
            with self.assertRaises(ValueError):
                decode_circle(ET.fromstring('<EntryStandard><Circle diameter="'+diameter+'"/></EntryStandard>'), {'x': 0, 'y': 0})
        with self.assertRaises(ValueError):
            decode_circle(ET.fromstring('<EntryStandard><RectCenter width="1" height="1"/></EntryStandard>'), {'x': 0, 'y': 0})


if __name__ == '__main__':
    unittest.main()
