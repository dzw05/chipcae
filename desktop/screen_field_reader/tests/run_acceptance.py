"""Single CTest aggregate: generate inputs, run every case, retain failure metrics."""
import argparse
import json
import os
from pathlib import Path
import resource
import shutil
import subprocess
import time

from generate_fixtures import generate, mutate

parser = argparse.ArgumentParser()
parser.add_argument('--fixtures', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
parser.add_argument('--reader', required=True)
args = parser.parse_args()
start = time.monotonic()
rc = 1
report = dict(eligible=False, numerical_acceptance='UNVERIFIED', skipped=0,
              input_cells=1000000, input_bytes=0, exchange_bytes=0, reader_launched=False)
args.output.mkdir(parents=True, exist_ok=True)
try:
    # Only our generated subdirectory is replaced; all reports survive until overwritten below.
    generated = args.output/'inputs'
    if generated.exists():
        shutil.rmtree(generated)
    spec = json.loads((args.fixtures/'reader-non-square.json').read_text())
    million = json.loads((args.fixtures/'reader-million.json').read_text())
    negatives = json.loads((args.fixtures/'reader-unavailable.json').read_text())
    if len(negatives['cases']) != 38 or len(million['expected']['ranges']) != 16:
        raise RuntimeError('required test cases or chunk expectations absent')
    generate(spec, generated/'non-square')
    generate(million, generated/'million')
    review_cases = ['definition_selection_binding', 'definition_native_binding', 'preview_selection',
                    'swapped_cells', 'repeated_vertex', 'vertex_order']
    for case in negatives['cases'] + [dict(name=n) for n in review_cases]:
        target = generated/case['name']
        shutil.copytree(generated/'non-square', target)
        mutate(target, case['name'])
    report['input_bytes'] = sum(p.stat().st_size for p in generated.rglob('*') if p.is_file())
    generator_rss = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss * 1024
    env = dict(os.environ, QT_QPA_PLATFORM='offscreen')
    report['reader_launched'] = True
    with (args.output/'reader.log').open('w') as log:
        child = subprocess.run([args.reader, str(generated), str(args.fixtures)],
                               env=env, stdout=log, stderr=subprocess.STDOUT, check=False)
    print((args.output/'reader.log').read_text(), end='', flush=True)
    rc = child.returncode
    # Linux ru_maxrss is the entire reader process, including Qt, VTK, HDF and failures.
    report['reader_peak_rss_bytes'] = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss * 1024
    report['generator_peak_rss_bytes'] = generator_rss
    report['whole_process_peak_rss_bytes'] = report['reader_peak_rss_bytes']
    if report['whole_process_peak_rss_bytes'] > 1_000_000_000:
        print('ASSERTION FAILED: whole-process RSS exceeds 1 GB', flush=True)
        rc = 1
    metrics = generated/'exchange.json'
    if metrics.exists():
        report.update(json.loads(metrics.read_text()))
    else:
        print('ASSERTION FAILED: missing reader exchange/coverage metrics', flush=True)
        rc = 1
except Exception as error:
    rc = 1
    report['error'] = repr(error)
    print('HARNESS ERROR:', repr(error), flush=True)
finally:
    report.setdefault('reader_peak_rss_bytes', resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss * 1024)
    report.setdefault('generator_peak_rss_bytes', resource.getrusage(resource.RUSAGE_SELF).ru_maxrss * 1024)
    report.setdefault('whole_process_peak_rss_bytes', report['reader_peak_rss_bytes'])
    report.update(exit_code=rc, wall_seconds=time.monotonic()-start)
    (args.output/'report.json').write_text(json.dumps(report, indent=2)+'\n')
    print('READER_METRICS ' + json.dumps(report), flush=True)
raise SystemExit(rc)
