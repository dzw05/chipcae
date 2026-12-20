# SPDX-License-Identifier: Apache-2.0
"""Additional public CLI and independent CPU operator acceptance coverage."""
import json
import os
from pathlib import Path
import subprocess
import sys
from support import Acceptance, ROOT


class Runtime(Acceptance):
    def test_independent_cpp_three_operators_at_required_cell_sizes(self):
        process = subprocess.run([os.environ['SCREEN_VV_NUMERICAL']], capture_output=True, text=True, check=True)
        records = json.loads(process.stdout)
        self.assertEqual(len(records), 9)
        self.assertEqual({r['cells'] for r in records}, {5000, 50000, 100000})
        for r in records:
            self.assertEqual(r['native_calls'], 1)
            self.assertLessEqual(r['relative_residual'], 3e-10)
            self.assertLess(r['max_cell_W'], 1e-8)
            self.assertLess(abs(r['global_W']), 1e-9)
            self.assertLessEqual(r['max_reference_error_K'], 1e-6)
            self.assertGreater(r['lifetime_rss_bytes'], 0)
            self.assertGreater(r['exchange_bytes'], 0)
        (self.output.parent / 'cpu-operator-measurements.json').write_text(process.stdout)

    def test_generation_and_all_replay_cli_modes(self):
        generated = self.output / 'generated'
        subprocess.run([sys.executable, '-B', str(ROOT / 'src/generate.py'), '--seed', '1218',
                        '--suite', 'interactive', '--output', str(generated)], capture_output=True, check=True)
        manifest = generated / 'manifest-1218-interactive.json'
        for mode in ('cold', 'rebuild', 'incremental'):
            target = self.output / mode
            subprocess.run([sys.executable, '-B', str(ROOT / 'src/replay.py'), '--manifest', str(manifest),
                            '--backend', 'synthetic/1', '--mode', mode, '--output', str(target)], capture_output=True, check=True)
            records = json.loads((target / 'replay.json').read_text())['results']
            self.assertEqual(len(records), 20)
            self.assertEqual(len(list((target / 'frozen').glob('*.json'))), 20)
            for r in records:
                self.physical_pass(r)
                self.assertLessEqual(r['max_difference_from_rebuild_K'], 1e-5)
