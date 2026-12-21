#!/usr/bin/env python3
"""One independent GNU time measurement per synthetic CLI invocation."""
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import time


def sha(data):
    return hashlib.sha256(data).hexdigest()


def measure(root, work, case, timer):
    request = dict(case['request'], workspace='.', output_dir='comparison')
    data = json.dumps(request, ensure_ascii=False, allow_nan=False).encode()
    for name in ('case-v3.json', 'section-6-1.json'):
        shutil.copyfile(root/'cost-inputs'/name, work/name)
    for rid in ('R01', 'R02'):
        (work/(rid+'.bin')).write_bytes(b'abc')
    start = time.monotonic_ns()
    proc = subprocess.run([timer, '-f', '%M', '-o', 'peak.kib',
                           root/'screen-compare', '--profile'], cwd=work,
                          input=data, capture_output=True, timeout=5, check=True)
    elapsed = time.monotonic_ns() - start
    stages = [json.loads(s) for s in proc.stderr.splitlines()]
    if [s['stage'] for s in stages] != ['read', 'parse', 'evaluate', 'write']:
        raise ValueError('missing stage evidence for ' + case['name'])
    response = json.loads(proc.stdout)
    code = response.get('diagnostics', [{}])[0].get('code')
    if code != case['assertions'].get('/diagnostics/0/code'):
        raise ValueError('unexpected diagnostic for ' + case['name'])
    return dict(name=case['name'], operation=request['op'], stages=stages,
                input_bytes=len(data), input_hash=sha(data), output_bytes=len(proc.stdout),
                output_hash=sha(proc.stdout), wall_ns=elapsed, diagnostic=code,
                rejection_ns=elapsed if code else 0,
                peak_rss_bytes=int((work/'peak.kib').read_text())*1024,
                largest_sample=max(stages, key=lambda s: s['rss_bytes'])['stage'])


def main():
    root = Path(__file__).resolve().parent
    timer = shutil.which('time')
    if not timer or platform.system() != 'Linux':
        raise SystemExit('Linux and external GNU time required for this measurement')
    raw = (root/'cost-inputs'/'acceptance.json').read_bytes()
    cases = json.loads(raw)
    report = dict(scope='synthetic offline leaf only', host=platform.platform(),
                  driver_sha256=sha((root/'screen-compare').read_bytes()),
                  fixtures_sha256=sha(raw), version='comparison/1', cases=[],
                  rss='GNU time %M KiB x 1024, /proc/self/status VmRSS at stage ends')
    dest = Path(os.environ.get('BF1_RESULTS', root))
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        for case in cases:
            work = Path(tmp)/case['name']
            work.mkdir()
            report['cases'].append(measure(root, work, case, timer))
    rows = report['cases']
    report['summary'] = dict(count=len(rows), total_ns=sum(r['wall_ns'] for r in rows),
                             peak_rss_bytes=max(r['peak_rss_bytes'] for r in rows),
                             rejection_ns=sum(r['rejection_ns'] for r in rows))
    with (dest/'screen-compare-cost.json').open('x') as out:
        json.dump(report, out, indent=2)
    print(json.dumps(report['summary']))


if __name__ == '__main__':
    main()
