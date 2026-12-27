import importlib.util
import json
import sys
from pathlib import Path
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent / 'tools'))
spec = importlib.util.spec_from_file_location('connections', HERE.parent.parent / 'tools/connections.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class Connections(unittest.TestCase):
    def test_inventory_and_missing_mapping(self):
        with tempfile.TemporaryDirectory() as directory:
            mapping = Path(directory) / 'mapping.json'
            mapping.write_text(json.dumps({'copper': 'copper',
                'via_plating_thickness_m@A|B#6e-05': 1e-05}))
            result = module.generate(HERE / 'two.xml', mapping)
            with self.assertRaisesRegex(ValueError, 'missing/ambiguous endpoint'):
                module.generate(HERE / 'two.xml', mapping, [])
            self.assertEqual(result['hole_count'], 2)
            self.assertEqual(result['by_span'], {'A->B': 2})
            self.assertEqual(result['by_net'], {'N': 2})
            self.assertAlmostEqual(result['connections'][0]['section']['wall_um'], 10)
            self.assertEqual(result['connections'][1]['section']['center_um'], [3000, 4000])
            mapping.write_text('{"copper":"copper"}')
            with self.assertRaisesRegex(ValueError, 'missing or ambiguous plating mapping'):
                module.generate(HERE / 'two.xml', mapping)


if __name__ == '__main__':
    unittest.main()
