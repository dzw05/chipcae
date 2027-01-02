"""Persist independent rational array vectors to an explicit output directory.

The constructor never imports or executes production code. Generated values are
synthetic SI data, not engineering goldens or production solver output.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tests'))
from acceptance_arrays import vectors


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output-dir', type=Path, required=True)
    out = parser.parse_args().output_dir
    out.mkdir(parents=True, exist_ok=True)
    manifest = []
    for name, fixture, expected, diagnostic in vectors():
        filename = name+'.json'
        fixture.update(case_id='arrays.'+name, reference_result='REJECT' if diagnostic else expected)
        (out / filename).write_text(json.dumps(fixture, indent=2, allow_nan=False)+'\n')
        manifest.append(dict(case_id='arrays.'+name, file=filename, diagnostic=diagnostic,
                             expected='REJECT' if diagnostic else expected))
    (out / 'array_cases.json').write_text(json.dumps(manifest, indent=2)+'\n')


if __name__ == '__main__':
    main()
