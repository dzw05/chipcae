"""Run every request, including every rejection, without fail-fast or skips."""
import importlib.util
import json
from pathlib import Path
import resource
import struct
import subprocess
import sys
import time


def require(ok, why):
    if not ok:
        raise AssertionError(why)


def equal(actual, expected):
    if isinstance(expected, dict):
        require(isinstance(actual, dict), 'expected object')
        for key, value in expected.items():
            require(key in actual, f'missing result field {key}')
            equal(actual[key], value)
    elif isinstance(expected, list):
        require(isinstance(actual, list) and len(actual)==len(expected), 'list shape mismatch')
        for a,b in zip(actual,expected): equal(a,b)
    elif isinstance(expected,(float,int)) and not isinstance(expected,bool):
        require(isinstance(actual,(float,int)) and not isinstance(actual,bool), 'expected number')
        require(struct.pack('>d',actual)==struct.pack('>d',expected), f'expected exact {expected}, got {actual}')
    else:
        require(type(actual) is type(expected) and actual==expected, f'expected {expected!r}, got {actual!r}')


def verify(row, code, report):
    require(isinstance(report.get('implementation'),list), 'implementation array missing')
    eng=report.get('engineering',{})
    require(eng.get('status')=='UNVERIFIED' and eng.get('eligible') is False,
            'synthetic functionality cannot certify engineering')
    require(bool(eng.get('missing_reason')), 'engineering missing evidence must explain why')
    items=report['implementation']
    require(len(items)==1, f"{row['case_id']}: expected one executed record, got {len(items)}")
    item=items[0]
    for key in ['case_id','expected','actual','status','missing_reason']:
        require(key in item, f'missing report field {key}')
    require(item['case_id']==row['case_id'], 'case identity mismatch')
    equal(item['expected'],row['expected'])
    require(item['status']==('FAIL' if row['reject'] else 'PASS'), 'incorrect implementation status')
    require((code>0) if row['reject'] else code==0, f'incorrect driver exit {code}')
    equal(item['actual'],row['expected'])
    if row['reject']: require(bool(item['missing_reason']), 'rejection lacks object diagnostic')


def main():
    driver,fixtures,out=Path(sys.argv[1]),Path(sys.argv[2]),Path(sys.argv[3])
    out.mkdir(parents=True,exist_ok=True)
    topology=subprocess.run([sys.argv[4]],capture_output=True,text=True,timeout=30)
    (out/'topology.stdout').write_text(topology.stdout)
    (out/'topology.stderr').write_text(topology.stderr)
    require(topology.returncode==0, 'structured library recovery failed: '+topology.stderr)
    spec=importlib.util.spec_from_file_location('oracle',fixtures/'generate.py')
    oracle=importlib.util.module_from_spec(spec); spec.loader.exec_module(oracle)
    frozen=(fixtures/'acceptance.json').read_bytes()
    require(oracle.render()==oracle.render()==frozen,'generator is not byte reproducible')
    try: oracle.exact(oracle.F(1,3))
    except ValueError: pass
    else: raise AssertionError('oracle accepts non-binary rational')
    rows=json.loads(frozen)
    require(rows and len({r['case_id'] for r in rows})==len(rows),'empty or duplicate manifest')
    require(sum(r['case_id'].startswith('sweep.') for r in rows)==162,'incomplete sweep')
    # Verify assertion machinery catches empty, missing, altered, and false-success records.
    probe=rows[0]
    good=dict(implementation=[dict(case_id=probe['case_id'],expected=probe['expected'],
        actual=probe['expected'],status='PASS',missing_reason=None)],
        engineering=dict(status='UNVERIFIED',eligible=False,missing_reason='no production evidence'))
    verify(probe,0,good)
    for broken in [dict(good,implementation=[]),dict(good,implementation=[{}]),
                   dict(good,implementation=[dict(good['implementation'][0],actual={})]),
                   dict(good,engineering=dict(status='PASS',eligible=True))]:
        try: verify(probe,0,broken)
        except AssertionError: pass
        else: raise AssertionError('aggregate failed to detect injected report fault')
    results=[]; start=time.monotonic(); exchanged=0
    for index,row in enumerate(rows):
        path=out/f'{index:03d}.request.json'
        # Expectations are never sent to the checker.
        request=dict(row['request'],case_id=row['case_id'])
        path.write_text(json.dumps(request,allow_nan=False)+'\n')
        tick=time.monotonic()
        proc=subprocess.run([str(driver),str(path)],capture_output=True,text=True,timeout=5)
        exchanged+=path.stat().st_size+len(proc.stdout.encode())+len(proc.stderr.encode())
        (out/f'{index:03d}.stdout').write_text(proc.stdout)
        (out/f'{index:03d}.stderr').write_text(proc.stderr)
        try:
            report=json.loads(proc.stdout)
            verify(row,proc.returncode,report)
            failure=None
        except (AssertionError,ValueError) as exc: failure=str(exc)
        result=dict(case_id=row['case_id'],expected=row['expected'],actual=proc.stdout,
                    status='FAIL' if failure else 'PASS',missing_reason=failure,
                    exit_code=proc.returncode,wall_s=time.monotonic()-tick)
        results.append(result)
        print(f"{result['status']} {row['case_id']}: {failure or 'assertions satisfied'}",flush=True)
    require(len(results)==len(rows),'manifest not fully executed')
    rss=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    summary=dict(implementation=results,engineering=dict(status='UNVERIFIED',eligible=False,
        retain_baseline=True,missing_reason='integration, method signatures and locked engineering limits absent'),
        metrics=dict(wall_s=time.monotonic()-start,input_cases=len(rows),exchange_B=exchanged,
                     self_peak_rss_B=rss if sys.platform=='darwin' else rss*1024,
                     pss='unavailable; no formal process-tree evidence',thermal_solves=0))
    (out/'report.json').write_text(json.dumps(summary,indent=2)+'\n')
    failed=sum(r['status']=='FAIL' for r in results)
    print(f'executed={len(results)} failed={failed} skipped=0')
    return int(failed!=0)


if __name__=='__main__':
    sys.exit(main())
