# SPDX-License-Identifier: Apache-2.0
"""Run frozen acceptance and additive review regressions under the single CTest."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest
from common import MISSING


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--float-vectors', required=True)
    parser.add_argument('--numerical', required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    args.output.mkdir(parents=True, exist_ok=True)
    os.environ['SCREEN_VV_OUTPUT'] = str(args.output.resolve())
    original = subprocess.run([sys.executable, '-B', str(root/'tests/aggregate.py'),
                               '--output', str(args.output), '--float-vectors', args.float_vectors,
                               '--numerical', args.numerical], check=False)
    from benchmark import request
    meshes = request('mesh_experiments', dict(supported=['global_structured', 'layerwise_structured',
                                                       'layerwise_local_refinement']), args.output)
    meshes_ok = all(meshes.get(k, {}).get('status') == 'PASS' for k in
                    ('global_structured', 'layerwise_structured', 'layerwise_local_refinement'))
    sys.path.insert(0, str(root/'review_tests'))
    suite = unittest.defaultTestLoader.loadTestsFromName('test_confirmed')
    review = unittest.TextTestRunner(verbosity=2).run(suite)
    summary = dict(mesh_studies=meshes, schema='screen-benchmark-aggregate/1', frozen_acceptance_exit=original.returncode,
                   review_executed=review.testsRun, review_failures=len(review.failures),
                   review_errors=len(review.errors), review_skips=len(review.skipped),
                   frozen_summary='tdd-summary.json', measurements='experiment-measurements.jsonl',
                   measured_summary='experiment-summary.json', cpu_measurements='cpu-operator-measurements.json',
                   missing=[dict(id=k, status='UNVERIFIED', owner='verification/product' if k in
                                 ('engineering_tolerances', 'original_tolerances', 'reference_stability') else 'solver') for k in MISSING])
    ok = original.returncode == 0 and meshes_ok and review.wasSuccessful() and not review.skipped and review.testsRun > 0
    summary['status'] = 'PASS' if ok else 'FAIL'
    (args.output/'aggregate-summary.json').write_text(json.dumps(summary, indent=2)+'\n')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
