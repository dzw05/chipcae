"""Deterministic adapter race regression using synthetic non-square inputs only."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_fixtures import generate

parser = argparse.ArgumentParser()
parser.add_argument('--fixtures', type=Path, required=True)
parser.add_argument('--reader', required=True)
args = parser.parse_args()
spec = json.loads((args.fixtures / 'reader-non-square.json').read_text())
with tempfile.TemporaryDirectory(prefix='reader-vtk-') as directory:
    root = Path(directory)
    for name in ('unchanged', 'identical', 'changed'):
        generate(spec, root / name)
    result = subprocess.run([args.reader, str(root)], check=False)
    raise SystemExit(result.returncode)
