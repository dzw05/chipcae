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


if __name__ == '__main__':
    unittest.main()
