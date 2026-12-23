"""Fail-closed discovery of successful BF1 substep receipts (no execution)."""
import json
from pathlib import Path

FIELDS = ('card', 'commit', 'layout_sha256', 'mapping_sha256',
          'command', 'command_version')


def select(root, expected, step):
    """Return all candidates and the first verified success in sorted path order.

    Each job carries reuse_identity; results/reuse-steps.json carries substep
    identity, status, exit_code and artifact SHA256. Legacy missing fields fail
    closed. A failed enclosing job may still have a proven successful substep.
    """
    import hashlib
    if any(k not in expected for k in FIELDS):
        raise ValueError('incomplete expected identity')
    if (not all(isinstance(expected[k], str) and expected[k] for k in FIELDS
                if k != 'command') or not isinstance(expected['command'], list)
            or not expected['command']
            or not all(isinstance(v, str) for v in expected['command'])):
        raise ValueError('invalid expected identity')
    candidates = sorted(set(Path(root).glob('*/job.json')) |
                        set(Path(root).glob('*/results/job.json')))
    audit = []
    selected = None
    for path in candidates:
        row = dict(path=str(path), matched_fields=[], rejected=[])
        try:
            job = json.loads(path.read_text())
            run = path.parent.parent if path.parent.name == 'results' else path.parent
            # A second dispatch record is authoritative too: never select one
            # convenient copy while ignoring conflicting metadata in the other.
            for copy in (run / 'job.json', run / 'results/job.json'):
                if copy.is_file() and json.loads(copy.read_text()) != job:
                    raise ValueError('conflicting job records')
            identity = job.get('reuse_identity', {})
            for key in FIELDS:
                if identity.get(key) == expected[key]:
                    row['matched_fields'].append(key)
                else:
                    row['rejected'].append(key)
            # Also bind the attestation to the real dispatch metadata.
            for key in ('card', 'commit'):
                if job.get(key) != expected[key]:
                    row['rejected'].append('job.' + key)
            if [*([job.get('action')] if job.get('action') != 'cmd' else []),
                *job.get('args', [])] != expected['command']:
                row['rejected'].append('job.command')
            run = path.parent.parent if path.parent.name == 'results' else path.parent
            receipt = json.loads((run / 'results/reuse-steps.json').read_text())[step]
            if receipt.get('identity') != expected:
                row['rejected'].append('step.identity')
            if receipt.get('status') != 'success' or type(receipt.get('exit_code')) is not int or receipt['exit_code'] != 0:
                row['rejected'].append('step.failure')
            artifacts = receipt.get('artifacts', {})
            if not artifacts:
                row['rejected'].append('step.no_artifacts')
            for relative, digest in artifacts.items():
                if Path(relative).is_absolute() or '..' in Path(relative).parts:
                    raise ValueError('unsafe artifact path')
                artifact = (run / 'results' / relative).resolve()
                artifact.relative_to((run / 'results').resolve())
                if hashlib.sha256(artifact.read_bytes()).hexdigest() != digest:
                    row['rejected'].append('artifact:' + relative)
            if not row['rejected'] and selected is None:
                selected = dict(path=str(path), matched_fields=list(FIELDS),
                                step=step, action='skip', compile=False)
        except (OSError, ValueError, KeyError, TypeError) as exc:
            row['rejected'].append(type(exc).__name__)
        audit.append(row)
    return dict(selected=selected, candidates=audit)


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument('root', type=Path)
    parser.add_argument('expected', type=Path)
    parser.add_argument('step')
    args = parser.parse_args()
    print(json.dumps(select(args.root, json.loads(args.expected.read_text()), args.step), indent=2))
