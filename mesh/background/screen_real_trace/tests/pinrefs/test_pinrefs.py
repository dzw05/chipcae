import importlib.util
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('pinrefs', Path(__file__).resolve().parents[2] / 'tools/pinrefs.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

FIXTURE = '''<IPC><EntryStandard id="P"><Circle diameter="1"/></EntryStandard>
<Package name="PK"><Pin number="1"/></Package>
<Component refDes="C" packageRef="PK"/>
<LayerFeature layerRef="TOP"><Set net="N"><Pad padstackDefRef="PS">
<Location x="0" y="0"/><StandardPrimitiveRef id="P"/>
<PinRef componentRef="C" pin="1"/></Pad></Set></LayerFeature></IPC>'''


class Audit(unittest.TestCase):
    def run_case(self, text):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'case.xml'
            path.write_text(text)
            return module.audit(path)

    def test_positive(self):
        result = self.run_case(FIXTURE)
        self.assertEqual(result['issues'], [])
        self.assertEqual(result['records'][0]['net'], 'N')
        self.assertIn('UNVERIFIED', result['connectivity'])

    def test_inherited_network_has_source_and_coverage(self):
        mask = '<LayerFeature layerRef="MASK"><Set><Pad padstackDefRef="PS"><Location x="0.00" y="0"/><StandardPrimitiveRef id="P"/><PinRef componentRef="C" pin="1"/></Pad></Set></LayerFeature>'
        result = self.run_case(FIXTURE.replace('</IPC>', mask + '</IPC>'))
        row = result['records'][1]
        self.assertEqual(row['net'], 'N')
        self.assertEqual(row['network_source_lines'], [result['records'][0]['line']])
        self.assertEqual(row['coverage_status'], 'PARENT_PRIMITIVE_OWNERSHIP_ONLY')
        self.assertEqual(result['issues'], [])

    def test_network_conflict_and_displaced_pin_are_not_inherited(self):
        extra = '<LayerFeature layerRef="MASK"><Set><Pad><Location x="2" y="0"/><StandardPrimitiveRef id="P"/><PinRef componentRef="C" pin="1"/></Pad></Set></LayerFeature>'
        result = self.run_case(FIXTURE.replace('</IPC>', extra + '</IPC>'))
        self.assertEqual(result['records'][1]['net'], '')
        conflict = FIXTURE.replace('net="N"', 'net="OTHER"').replace('<IPC>', '').replace('</IPC>', '')
        result = self.run_case(FIXTURE.replace('</IPC>', conflict + extra.replace('x="2"', 'x="0"') + '</IPC>'))
        self.assertEqual(result['records'][-1]['net'], '')
        self.assertTrue(result['issues'])

    def test_extra_primitive_has_definition_and_source(self):
        result = self.run_case(FIXTURE.replace('</IPC>', '<PadstackPadDef><StandardPrimitiveRef id="P"/></PadstackPadDef></IPC>'))
        row = result['primitive_without_pinref'][0]
        self.assertEqual(row['parent'], 'PadstackPadDef')
        self.assertTrue(row['definition_lines'])
        self.assertGreater(row['byte'], 0)

    def test_real_hole_candidate_inventory(self):
        text = FIXTURE.replace('<IPC>', '<IPC><Layer name="DRILL"><Span fromLayer="TOP" toLayer="BOT"/></Layer>')
        text = text.replace('</IPC>', '<LayerFeature layerRef="DRILL"><Set net="N" geometry="PS"><Hole x="0" y="0"/></Set></LayerFeature></IPC>')
        result = self.run_case(text)['endpoint_reconciliation'][0]
        self.assertEqual(len(result['candidates']), 1)
        self.assertEqual(result['candidates'][0]['padstack'], 'PS')
        self.assertIn('UNVERIFIED', result['status'])
        self.assertIn('endpoint padstack is not one-to-one', result['errors'])
        self.assertNotEqual(result['hole_byte'], result['candidates'][0]['byte'])
        missing = self.run_case(text.replace('geometry="PS"', ''))['endpoint_reconciliation'][0]
        self.assertIn('hole padstack missing: cannot certify unique ownership', missing['errors'])

    def test_owned_endpoints_and_shared_hole(self):
        text = FIXTURE.replace('<IPC>', '<IPC><Layer name="DRILL"><Span fromLayer="TOP" toLayer="BOT"/></Layer>')
        text = text.replace('</IPC>', '<LayerFeature layerRef="BOT"><Set net="N"><Pad padstackDefRef="PS"><Location x="0" y="0"/><StandardPrimitiveRef id="P"/></Pad></Set></LayerFeature><LayerFeature layerRef="DRILL"><Set net="N" geometry="PS"><Hole x="0" y="0"/></Set></LayerFeature></IPC>')
        self.assertEqual(self.run_case(text)['endpoint_reconciliation'][0]['identity_status'], 'PASS_IDENTITY_ONLY')
        text = text.replace('<Hole x="0" y="0"/>', '<Hole x="0" y="0"/><Hole x="0.0" y="0.00"/>')
        rows = self.run_case(text)['endpoint_reconciliation']
        self.assertTrue(all('padstack location shared by holes' in r['errors'] for r in rows))

    def test_missing_component(self):
        result = self.run_case(FIXTURE.replace('componentRef="C"', 'componentRef="missing"'))
        self.assertIn('missing/ambiguous component', result['issues'][0]['errors'])

    def test_missing_pin(self):
        result = self.run_case(FIXTURE.replace('pin="1"', 'pin="2"'))
        self.assertIn('missing/ambiguous package pin', result['issues'][0]['errors'])

    def test_missing_geometry(self):
        result = self.run_case(FIXTURE.replace('<StandardPrimitiveRef id="P"/>', ''))
        self.assertIn('missing/ambiguous parent pad primitive', result['issues'][0]['errors'])

    def test_missing_net(self):
        result = self.run_case(FIXTURE.replace(' net="N"', ''))
        self.assertIn('missing net/layer/location', result['issues'][0]['errors'])

    def test_duplicate(self):
        result = self.run_case(FIXTURE.replace('</Pad>', '<PinRef componentRef="C" pin="1"/></Pad>'))
        self.assertEqual(len(result['duplicates']), 1)


class EndpointCandidates(unittest.TestCase):
    def setUp(self):
        self.hole = dict(line=10, net='N', padstack='PS', x='0', y='1', layers=['TOP', 'BOT'])
        self.pads = [dict(line=i, net='N', padstack='PS', x='0.0', y='1.00', layer='TOP')
                     for i in (20, 21)]

    def check(self, holes=None, pads=None):
        return module.reconcile_endpoints(holes if holes is not None else [self.hole],
                                          pads if pads is not None else self.pads)

    def test_pair(self):
        row = self.check()[0]
        self.assertEqual(row['errors'], [])
        self.assertEqual(row['endpoints']['TOP'], [20, 21])
        self.assertEqual(row['endpoints']['BOT'], [])

    def test_missing_or_wrong_identity(self):
        for field, value in [('net', 'OTHER'), ('padstack', 'OTHER'), ('x', '2'), ('layer', 'MID')]:
            with self.subTest(field=field):
                self.assertIn('no endpoint pair', self.check(pads=[dict(p, **{field: value}) for p in self.pads])[0]['errors'])

    def test_multiple_primitives(self):
        self.assertIn('ambiguous endpoint', self.check(pads=self.pads + [dict(self.pads[0], line=22)])[0]['errors'])

    def test_shared_pair(self):
        rows = self.check(holes=[self.hole, dict(self.hole, line=11)])
        self.assertTrue(all('endpoint shared by holes' in r['errors'] for r in rows))

    def test_repeated_source_is_not_pair(self):
        self.assertIn('duplicate primitive source', self.check(pads=[self.pads[0]] * 2)[0]['errors'])

    def test_invalid_coordinates_or_missing_metadata(self):
        for change in [dict(x='NaN'), dict(x='Infinity'), dict(net=''), dict(layers=[])]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                self.check(holes=[dict(self.hole, **change)])


if __name__ == '__main__':
    unittest.main()
