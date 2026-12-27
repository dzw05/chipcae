import copy
import hashlib
import json
import tempfile
import unittest
from pathlib import Path
from reuse_receipt import FIELDS, select
from resume_source_map import resume
from unittest.mock import patch


class ReuseTests(unittest.TestCase):
    def test_discovery_and_identity_rejections(self):
        for location in ('job.json', 'results/job.json'):
            with self.subTest(location=location), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                run = root / 'run'
                results = run / 'results'
                results.mkdir(parents=True)
                artifact = results / 'source-map'
                artifact.write_text('synthetic')
                identity = dict(card='synthetic', commit='abc', layout_sha256='layout',
                                mapping_sha256='mapping', command=['python3', 'audit.py'],
                                command_version='v1')
                job = dict(card='synthetic', commit='abc', action='cmd',
                           args=identity['command'], reuse_identity=identity)
                step = dict(identity=identity, status='success', exit_code=0,
                            artifacts={'source-map': hashlib.sha256(artifact.read_bytes()).hexdigest()})
                path = run / location
                def write(j=job, s=step):
                    path.write_text(json.dumps(j))
                    (results / 'reuse-steps.json').write_text(json.dumps({'source-map': s}))
                write()
                found = select(root, identity, 'source-map')['selected']
                self.assertEqual(found['path'], str(path))
                self.assertEqual(found['matched_fields'], list(FIELDS))
                self.assertEqual(found['action'], 'skip')
                self.assertFalse(found['compile'])
                with patch('subprocess.run', side_effect=AssertionError('must not execute')), patch('subprocess.Popen', side_effect=AssertionError('must not compile')):
                    self.assertEqual(resume(root, identity, root / 'out'), 0)
                self.assertEqual((root / 'out/source-map').read_text(), 'synthetic')
                # Conflicting duplicate dispatch metadata must poison both paths.
                other = results / 'job.json' if location == 'job.json' else run / 'job.json'
                other.write_text(json.dumps(dict(job, commit='conflicting')))
                self.assertIsNone(select(root, identity, 'source-map')['selected'])
                other.unlink()
                for key in FIELDS:
                    changed = copy.deepcopy(identity)
                    changed[key] = ['different'] if key == 'command' else 'different'
                    self.assertIsNone(select(root, changed, 'source-map')['selected'], key)
                failed = dict(step, status='failed', exit_code=1)
                write(s=failed)
                self.assertIsNone(select(root, identity, 'source-map')['selected'])
                write(j={k:v for k,v in job.items() if k != 'reuse_identity'})
                self.assertIsNone(select(root, identity, 'source-map')['selected'])
                write()
                artifact.write_text('tampered')
                self.assertIsNone(select(root, identity, 'source-map')['selected'])


if __name__ == '__main__':
    unittest.main(verbosity=2)
