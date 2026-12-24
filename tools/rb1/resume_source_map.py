"""Resume only a proven successful source-map substep; never compile or reparse XML."""
import argparse
import json
import shutil
from pathlib import Path
from reuse_receipt import select


def resume(root, expected, output):
    decision = select(root, expected, 'source-map')
    output.mkdir(parents=True, exist_ok=True)
    (output / 'reuse-selection.json').write_text(json.dumps(decision, indent=2))
    if decision['selected'] is None:
        return 2  # Missing evidence is a blocker, not permission to repeat diagnostics.
    path = Path(decision['selected']['path'])
    run = path.parent.parent if path.parent.name == 'results' else path.parent
    receipt = json.loads((run / 'results/reuse-steps.json').read_text())['source-map']
    for relative in receipt['artifacts']:
        destination = output / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(run / 'results' / relative, destination)
    shutil.copyfile(path, output / 'job.json')
    return 0


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('root', type=Path)
    parser.add_argument('expected', type=Path)
    parser.add_argument('--out', '-o', required=True, type=Path)
    args = parser.parse_args()
    raise SystemExit(resume(args.root, json.loads(args.expected.read_text()), args.out))
