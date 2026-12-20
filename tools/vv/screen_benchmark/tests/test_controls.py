"""Requested controls must be enforced before any native solve in every replay mode."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'src'))
from generate import generate

class Controls(unittest.TestCase):
    def test_invalid_controls_never_solve(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            manifest = generate(dict(seed=1218, suite='interactive'), root / 'generated')
            for mode in ('cold', 'rebuild', 'incremental'):
                for key, value in [('budget', {'native_solves': 0}), ('mesh', 'layerwise_local_refinement'), ('pc', 'unavailable'), ('operator', 'unavailable')]:
                    with self.subTest(mode=mode, control=key):
                        m = copy.deepcopy(manifest)
                        m['versions'] = m['versions'][:1]
                        m['versions'][0][key] = value
                        source = root / 'manifest.json'
                        source.write_text(json.dumps(m))
                        out = root / (mode + key)
                        p = subprocess.run([sys.executable, str(Path(__file__).resolve().parents[1]/'src/replay.py'), '--manifest', str(source), '--backend', 'synthetic/1', '--mode', mode, '--output', str(out)], capture_output=True, text=True)
                        self.assertNotEqual(p.returncode, 0)
                        result = json.loads((out/'replay.json').read_text())
                        self.assertNotEqual(result['status'], 'PASS')
                        self.assertEqual(result['native_calls'], 0)
                        self.assertFalse((out/'frozen').exists())
