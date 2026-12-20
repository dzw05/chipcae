# SPDX-License-Identifier: Apache-2.0
"""Cost accounting and applicability are distinct from synthetic correctness."""
import math
import statistics


def report(p):
    times = sorted(p['interactive_s'])
    missing = p.get('missing', [])
    batch = p['batch']
    savings = p['whole_run_s']['cold']-p['whole_run_s']['incremental']
    return dict(interactive=dict(median_s=statistics.median(times), p95_s=times[math.ceil(.95*len(times))-1],
                                 max_s=max(times), p95_estimator='nearest_rank'),
                batch=dict(candidates_per_s=batch['candidates']/batch['wall_s'],
                           first_qualifying_time_s=None, qualification_missing_reason='qualification criteria or candidate qualification records missing'),
                net_whole_run_savings_s=savings, speedup_proven=savings > 0 and not missing,
                engineering_status='UNVERIFIED', formal_product_acceptance=False,
                harness_status='PASS', numerical_status='UNVERIFIED', measured_cost_status='PASS',
                missing=[dict(id=m, owner='verification/product' if m == 'engineering_tolerances' else 'solver') for m in missing],
                owners={'engineering_tolerances': 'verification/product', 'solver_evidence': 'solver'},
                stages_s=p.get('stage_s', {}))


def main():
    import argparse
    from pathlib import Path
    from common import strict_load, encoded, publish
    parser = argparse.ArgumentParser()
    parser.add_argument('--input', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    publish(args.output, 'report.json', encoded(report(strict_load(args.input.read_text()))))


if __name__ == '__main__':
    main()
