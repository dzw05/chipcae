# SPDX-License-Identifier: Apache-2.0
"""Durable measurements outside acceptance temporary directories."""
import os
from pathlib import Path
from common import MISSING, encoded, identity, strict_load


def persist(operation, payload, result, output, measured=None):
    root = Path(os.environ.get('SCREEN_VV_OUTPUT', str(Path(output).parent / (Path(output).name+'-evidence'))))
    root.mkdir(parents=True, exist_ok=True)
    gaps = [dict(id=k, status='UNVERIFIED', owner='verification/product' if k in ('engineering_tolerances', 'original_tolerances', 'reference_stability') else 'solver') for k in MISSING]
    try:
        digest = identity(payload)
    except (ValueError, TypeError):
        digest = None
    record = dict(operation=operation, payload_identity=digest, result=result, measured_cost=measured, missing=gaps)
    # Append-only records include each actual attempt, including repeated failures.
    with (root / 'experiment-measurements.jsonl').open('ab') as stream:
        stream.write(encoded(record)+b'\n')
    summary_path = root / 'experiment-summary.json'
    previous = strict_load(summary_path.read_text()) if summary_path.exists() else {}
    measured = measured or result.get('cost', {})
    totals = previous.get('measured_totals', dict(wall_s=0., failure_s=0., attempts=0))
    totals['wall_s'] += measured.get('wall_s', 0.)
    totals['failure_s'] += measured.get('failure_s', 0.)
    totals['attempts'] += 1
    summary = dict(measured_totals=totals, acceptance_summary='tdd-summary.json', cpu_measurements='cpu-operator-measurements.json', schema='screen-benchmark-measurements/1', records='experiment-measurements.jsonl',
                   engineering_status='UNVERIFIED', missing=gaps, formal_product_acceptance=False)
    (root / 'experiment-summary.json').write_bytes(encoded(summary)+b'\n')
