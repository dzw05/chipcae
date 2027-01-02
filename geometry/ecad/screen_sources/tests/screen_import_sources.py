"""TEST-FIRST internal adapter contract. Every prefix is replayed in isolation.

Bridge input: {history: [request, ...]}; output: final operation result.
The future bridge owns temporary persistence and captures immutable preimages;
state_unchanged/history_unchanged compare bytes, never regenerated JSON.
Identity aliases die-N denote allocation ordinal, not production ID spelling.
rule_fixture is a test-only injected N1 response, never a production fallback.
"""
import json
import resource
import subprocess
import sys
import time
import unittest
from pathlib import Path

BRIDGE, VECTORS = sys.argv[1:]
CASES = json.loads(Path(VECTORS).read_text(encoding='utf-8'))
START = time.monotonic()
COUNTS = {'scenarios': 0, 'operations': 0, 'assertions': 0, 'exchange_bytes': 0}


def lookup(value, path):
    for key in path.split('.'):
        value = value[int(key)] if isinstance(value, list) else value[key]
    return value


class Acceptance(unittest.TestCase):
    def test_all_branches(self):
        self.assertGreaterEqual(len(CASES), 70, 'missing acceptance scenarios')
        self.assertEqual(len(CASES), len({case['name'] for case in CASES}))
        for raw, expected in [
            ('', 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855'),
            ('abc', 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad')]:
            process = subprocess.run([BRIDGE], input=json.dumps({'history': [
                {'op': 'digest_raw', 'raw': raw}]})+'\n', text=True,
                capture_output=True, timeout=5, check=False)
            self.assertEqual(process.returncode, 0, process.stderr)
            self.assertEqual(json.loads(process.stdout)['sha256'], expected)
        for case in CASES:
            COUNTS['scenarios'] += 1
            self.assertTrue(case['steps'], 'empty branch: '+case['name'])
            history = []
            for index, step in enumerate(case['steps']):
                history.append(step['request'])
                wire = json.dumps({'history': history}, ensure_ascii=False, allow_nan=False)
                COUNTS['operations'] += 1
                process = subprocess.run([BRIDGE], input=wire+'\n', text=True,
                                         capture_output=True, timeout=5, check=False)
                COUNTS['exchange_bytes'] += len(wire.encode()) + len(process.stdout.encode())
                with self.subTest(branch=case['name'], operation=index, check='bridge'):
                    self.assertEqual(process.returncode, 0, process.stderr)
                try:
                    result = json.loads(process.stdout)
                except ValueError as error:
                    self.fail(f"invalid bridge JSON for {case['name']}: {error}")
                for path, expected in step['expect'].items():
                    COUNTS['assertions'] += 1
                    with self.subTest(branch=case['name'], operation=index, field=path):
                        try:
                            actual = lookup(result, path)
                        except (KeyError, IndexError, TypeError) as error:
                            self.fail(f'missing {path}: {error}; response={result}')
                        if isinstance(expected, dict) and expected == {'nonempty': True}:
                            self.assertIsInstance(actual, str)
                            self.assertTrue(actual)
                        else:
                            self.assertEqual(actual, expected, f'response={result}')
        self.assertEqual(COUNTS['scenarios'], len(CASES))
        self.assertEqual(COUNTS['operations'], sum(len(c['steps']) for c in CASES))
        self.assertGreater(COUNTS['assertions'], 0, 'empty assertion set')


if __name__ == '__main__':
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(Acceptance)
    outcome = unittest.TextTestRunner(verbosity=2).run(suite)
    print(json.dumps(dict(COUNTS, wall_seconds=time.monotonic()-START,
                          peak_rss_KiB=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,
                          input_scenarios=len(CASES),
                          scope='synthetic adapter only; not formal numerical acceptance'), sort_keys=True))
    sys.exit(0 if outcome.wasSuccessful() and outcome.testsRun > 0 else 1)
