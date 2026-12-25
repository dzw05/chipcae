"""Supplemental integrity checks against the offline driver and public fixtures."""
import copy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

driver, fixtures = (Path(x).resolve() for x in sys.argv[1:])
request = json.loads((fixtures / 'acceptance.json').read_text())[0]['request']
golden = json.loads((fixtures / 'comparison.json').read_text())
errors = []


def invoke(req, work):
    proc = subprocess.run([driver], input=json.dumps(req).encode(), cwd=work,
                          capture_output=True, check=True, timeout=5)
    return json.loads(proc.stdout)


def manifest(work):
    return {p: p.read_bytes() for p in work.rglob('*') if p.is_file()}


def check(name, req, expected, corrupt=None):
    with tempfile.TemporaryDirectory(dir='.') as directory:
        work = Path(directory)
        for side in ('R01', 'R02'):
            (work / (side + '.bin')).write_bytes(b'abc')
        if corrupt:
            invoke(req, work)
            record = next(work.glob('comparison/*/record.json'))
            data = json.loads(record.read_text())
            data[corrupt] = '0' * 64
            record.write_text(json.dumps(data))
        before = manifest(work)
        reply = invoke(req, work)
        if isinstance(expected, tuple):
            diagnostic = reply.get('diagnostics', [{}])[0]
            ok = ((diagnostic.get('code'), diagnostic.get('pointer')) == expected
                  and diagnostic.get('reason') and diagnostic.get('object'))
        else:
            ok = expected(reply)
        if not ok or manifest(work) != before:
            errors.append(name)
        print('FAIL' if name in errors else 'PASS', name)


check('overflow', dict(op='canonical_bytes', raw='1e999'), ('INPUT_INVALID', ''))
check('controls', dict(op='canonical_bytes', raw='"\\u000b\\u007f"'),
      lambda r: r.get('canonical') == '"\\u000b\x7f"')
payload = request['source']['results']['R01']['payload']
check('versioned view', dict(op='validate_result', raw=json.dumps(dict(payload, schema='screen/1'))),
      lambda r: r.get('valid') is True)
bad = copy.deepcopy(request)
del bad['source']['relations']['reuse_sources']
check('missing relation', bad, ('INPUT_INVALID', '/relations/reuse_sources'))
for field in ('comparison', 'assessment_hash'):
    check('corrupt ' + field, request, ('INTEGRITY_FAILED', '/store'), field)
for section, field, value in [('left', 'result_hash', 'bad'), ('right', 'native_mesh_sig', 'A'*64),
                              ('evidence', 'tolerance_lock_sha256', 'bad')]:
    doc = copy.deepcopy(golden)
    del doc['assessment_hash']
    doc[section][field] = value
    raw = json.dumps(doc, sort_keys=True, separators=(',', ':')).encode()
    doc['assessment_hash'] = hashlib.sha256(raw).hexdigest()
    check(field, dict(op='read_comparison', raw=json.dumps(doc)),
          ('INPUT_INVALID', '/' + section + '/' + field))
for fp, source in [(None, 'R01'), ('', 'R01'), ('same', None), ('same', '')]:
    claim = dict(object_id='K', dependency_fingerprint=fp, action='reuse')
    check(f'bad reuse {fp!r} {source!r}', dict(op='audit_reuse', left={'K': fp}, right={'K': fp},
          records={'r': dict(claim, source_result_id=source)},
          actual_records=[dict(claim, source=source, evidence_ref='r')]),
          lambda r: r['audit']['K']['hit'] is False and r['audit']['K']['actual'] == 'unknown')
check('unknown edge', dict(op='affected_descendants', invalid='a', edges=[
    dict(source='a', target='b', action='unknown', evidence_ref='r')]),
    lambda r: r.get('affected') == [])
check('known violation', dict(op='layer_verdicts', evidence={'mapping': {'status': 'FAIL'}}),
      lambda r: r['mapping']['status'] == 'FAIL' and r['equivalence']['status'] == 'UNVERIFIED')
if errors:
    sys.exit(f'{len(errors)} integrity checks failed')
