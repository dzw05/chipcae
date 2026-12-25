"""One aggregate, all branches mandatory. No pytest skips or assert optimization."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import resource
import shutil
import struct
import subprocess
import time


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def pointer(value, path):
    for part in path.split('/')[1:]:
        part = part.replace('~1', '/').replace('~0', '~')
        if isinstance(value, list):
            value = value[int(part)]
        else:
            require(isinstance(value, dict) and part in value,
                    f'{path}: expected field, got {value!r}')
            value = value[part]
    return value


def equal(actual, expected, path):
    # Nonphysical auxiliary tolerance only; identities and integer counts stay exact.
    if isinstance(expected, float):
        require(isinstance(actual, (float, int)) and not isinstance(actual, bool)
                and math.isfinite(actual) and
                abs(actual-expected) <= 1e-10 + 5.5e-6*abs(expected),
                f'{path}: expected {expected!r}, got {actual!r}')
    else:
        require(actual == expected and (not isinstance(expected, (int, bool)) or
                type(actual) is type(expected)),
                f'{path}: expected {expected!r}, got {actual!r}')


def bits_tree(value):
    if isinstance(value, dict):
        return {k: bits_tree(v) for k, v in value.items()}
    if isinstance(value, list):
        return [bits_tree(v) for v in value]
    if isinstance(value, (float, int)) and not isinstance(value, bool):
        # Negative zero is deliberately normalized by the contract.
        return struct.pack('>d', float(value) if value else 0.0).hex()
    return value


def check(value, rule):
    kind = rule['kind']
    if kind == 'equal_paths':
        left, right = [pointer(value, p) for p in rule['paths']]
        require(left is not None and left == right, f'{rule}: unequal or absent evidence')
        return
    if kind == 'roundtrip':
        raw = pointer(value, rule['path'])
        equal(bits_tree(json.loads(raw)), bits_tree(json.loads(rule['raw'])), rule['path'])
        return
    actual = pointer(value, rule['path'])
    if kind == 'nonempty':
        require(isinstance(actual, str) and bool(actual.strip()), f'{rule}: empty attribution')
    elif kind == 'equal':
        equal(actual, rule['value'], rule['path'])
    elif kind == 'length':
        equal(len(actual), rule['value'], rule['path'])
    elif kind == 'missing':
        require(isinstance(actual, list), f'{rule}: missing array required')
        matches = [x for x in actual if x.get('field') == rule['field']]
        require(bool(matches), f'{rule}: missing attribution absent')
        for item in matches:
            require(set(item) == {'field', 'code', 'reason'} and
                    all(isinstance(x, str) and x for x in item.values()), f'{rule}: malformed attribution')
        if 'code' in rule:
            require(any(x['code'] == rule['code'] for x in matches), f'{rule}: wrong missing code')
    else:
        raise AssertionError('unknown assertion kind '+kind)


def manifest(root):
    return {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in root.rglob('*') if p.is_file()}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--driver', required=True, type=Path)
    parser.add_argument('--fixtures', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    driver = args.driver.resolve()
    cases = json.loads((args.fixtures/'acceptance.json').read_text())
    names = [c['name'] for c in cases]
    require(len(names) == len(set(names)) and len(names) == 144, 'missing/duplicate mandatory cases')
    args.output.mkdir(parents=True, exist_ok=True)
    rows = []
    started = time.monotonic()
    for case in cases:
        work = args.output/case['name']
        if work.exists():
            shutil.rmtree(work)
        work.mkdir()
        # Real bytes for protected inputs, immutable source, index and ledger.
        for file in ('case-v3.json', 'non-square-index.json', 'section-6-1.json', 'source.json'):
            shutil.copyfile(args.fixtures/file, work/file)
        for rid in ('R01', 'R02'):
            (work/(rid+'.bin')).write_bytes(b'abc')
        (work/'index.json').write_text('{"published":["R01","R02"]}\n')
        (work/'ledger.json').write_text('{"heat_calls":2,"next_result":3}\n')
        before = manifest(work)
        request = dict(case['request'], workspace='.', output_dir='comparison')
        data = json.dumps(request, ensure_ascii=False, allow_nan=False).encode()
        tick = time.monotonic()
        errors = []
        stdout = b''
        try:
            proc = subprocess.run([str(driver)], input=data, capture_output=True,
                                  cwd=work, timeout=5, check=False,
                                  env=dict(os.environ, PYTHONDONTWRITEBYTECODE='1'))
            stdout = proc.stdout
            (args.output/(case['name']+'.stdout')).write_bytes(stdout)
            (args.output/(case['name']+'.stderr')).write_bytes(proc.stderr)
            require(proc.returncode == 0, f'adapter exit {proc.returncode}: {proc.stderr!r}')
            value = json.loads(stdout)
            require(isinstance(value, dict),
                    f'missing comparison implementation: expected response object, got {value!r}')
            for path, expected in case['assertions'].items():
                equal(pointer(value, path), expected, path)
            for rule in case.get('checks', []):
                check(value, rule)
        except (AssertionError, ValueError, KeyError, TypeError, IndexError,
                subprocess.TimeoutExpired) as exc:
            errors.append(str(exc))
        after = manifest(work)
        if any(after.get(p) != digest for p, digest in before.items()):
            errors.append('protected input/index/ledger/attachment bytes changed')
        created = set(after)-set(before)
        if not case.get('writes', False) and created:
            errors.append(f'rejected/read-only request wrote files: {sorted(created)}')
        if any(not p.startswith('comparison/') for p in created):
            errors.append(f'output escaped comparison directory: {sorted(created)}')
        if case.get('writes', False) and not created:
            errors.append('accepted comparison did not persist immutable comparison/evidence')
        elapsed = time.monotonic()-tick
        # Linux reports KiB, Darwin bytes; this is leaf evidence, never a product gate.
        rss = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
        row = dict(name=case['name'], status='FAIL' if errors else 'PASS', errors=errors,
                   wall_s=elapsed, input_bytes=len(data), output_bytes=len(stdout),
                   peak_rss_bytes=rss*(1 if os.uname().sysname == 'Darwin' else 1024),
                   step_rss_bytes=None, step_rss_reason='child exited; live sampling unavailable',
                   failure_cost_s=elapsed if errors else 0, files=len(after))
        rows.append(row)
        print(f"{row['status']}: {case['name']}: {'; '.join(errors)}", flush=True)
    failed = sum(row['status'] == 'FAIL' for row in rows)
    summary = dict(required=len(cases), executed=len(rows), passed=len(rows)-failed,
                   failed=failed, skipped=0, timeout=sum('timed out' in str(r['errors']) for r in rows),
                   wall_s=time.monotonic()-started, branches=rows)
    (args.output/'branches.json').write_text(json.dumps(summary, indent=2)+'\n')
    print(json.dumps({k: v for k, v in summary.items() if k != 'branches'}))
    return int(failed != 0 or len(rows) != len(cases))


if __name__ == '__main__':
    raise SystemExit(main())
