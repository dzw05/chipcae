"""A successful reader must not mask malformed or unreadable exchange metrics."""
import json
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import types
from unittest.mock import patch

harness = Path(__file__).with_name('run_acceptance.py')
fixtures = harness.parent.parent/'fixtures'
for unreadable in (False, True):
    with tempfile.TemporaryDirectory() as tmp:
        output = Path(tmp)
        def successful_child(*args, **kwargs):
            metrics = output/'inputs/exchange.json'
            metrics.parent.mkdir(exist_ok=True)
            if unreadable:
                metrics.mkdir()
            else:
                metrics.write_text('{malformed')
            return subprocess.CompletedProcess([], 0)
        fake = types.ModuleType('generate_fixtures')
        fake.generate = lambda *args: None
        fake.mutate = lambda *args: None
        argv = [str(harness), '--fixtures', str(fixtures), '--output', tmp, '--reader', 'fake']
        with patch.dict(sys.modules, generate_fixtures=fake), patch.object(sys, 'argv', argv), \
                patch('shutil.copytree'), patch('subprocess.run', successful_child), \
                patch('resource.getrusage', return_value=types.SimpleNamespace(ru_maxrss=1)):
            try:
                runpy.run_path(str(harness), run_name='__main__')
            except SystemExit as error:
                assert error.code != 0, 'harness exception must fail after successful child'
            else:
                raise AssertionError('harness must exit')
        report = json.loads((output/'report.json').read_text())
        assert report['exit_code'] != 0 and 'error' in report
