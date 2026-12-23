"""Synthetic legacy receipt regression checks; no real case data."""
import hashlib
import json
import tempfile
import unittest
from pathlib import Path
from legacy_source_receipt import command_version, verify


class LegacyReceiptTest(unittest.TestCase):
    def test_identity_and_seal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            run, parent = root / 'run', root / 'inventory'
            for directory in (run, parent):
                (directory / 'results').mkdir(parents=True)
            argv = ['python3', '-c', 'pass']
            job = dict(card='synthetic', commit='c', action='cmd', args=argv)
            expected = dict(card='synthetic', commit='c', command=argv,
                            command_version=command_version(argv),
                            layout_sha256='layout', mapping_sha256='mapping')

            def write(directory, name, value):
                (directory / 'results' / name).write_text(json.dumps(value))

            def seal(directory):
                result = directory / 'results'
                (result / 'SHA256SUMS').write_text(''.join(
                    hashlib.sha256(p.read_bytes()).hexdigest() + '  ./' + p.name + '\n'
                    for p in sorted(result.iterdir()) if p.name != 'SHA256SUMS'))

            for directory in (run, parent):
                (directory / 'job.json').write_text(json.dumps(job))
            write(run, 'stages.json', dict(cmd=dict(rc=0, argv=argv)))
            write(run, 'summary.json', dict(job, rc=0))
            write(parent, 'input-sha.json', [dict(sha256=s, expected=s)
                                            for s in ('layout', 'mapping')])
            (parent / 'results/copper-inventory.tsv').write_text('synthetic copper')
            inventory_sha = hashlib.sha256(b'synthetic copper').hexdigest()
            write(run, 'source-map-summary.json', dict(commit='c', source_sha256='layout',
                  inventory=str(parent / 'results/copper-inventory.tsv'),
                  inventory_sha256=inventory_sha, matched=17781, ambiguous=[], coverage_verified=0))
            write(run, 'spr-source-map.jsonl', dict(synthetic=True))
            seal(parent)
            seal(run)
            self.assertEqual(verify(run, parent, expected)['action'], 'skip')
            # Both job locations work; conflicting copies fail closed.
            (run / 'job.json').rename(run / 'results/job.json')
            self.assertEqual(verify(run, parent, expected)['coverage_verified'], 0)
            for field in expected:
                wrong = dict(expected)
                wrong[field] = ['wrong'] if field == 'command' else 'wrong'
                with self.subTest(field=field), self.assertRaises(ValueError):
                    verify(run, parent, wrong)
            write(run, 'spr-source-map.jsonl', dict(tampered=True))
            with self.assertRaises(ValueError):
                verify(run, parent, expected)
            seal(run)
            write(run, 'stages.json', dict(cmd=dict(rc=1, argv=argv)))
            seal(run)
            with self.assertRaises(ValueError):
                verify(run, parent, expected)


if __name__ == '__main__':
    unittest.main()
