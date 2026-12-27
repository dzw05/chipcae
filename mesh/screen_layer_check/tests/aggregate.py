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
    require(isinstance(report, dict), 'report must be an object')
    require(isinstance(report.get('implementation'),list), 'implementation array missing')
    eng=report.get('engineering',{})
    require(isinstance(eng, dict), 'engineering must be an object')
    require(eng.get('status')=='UNVERIFIED' and eng.get('eligible') is False,
            'synthetic functionality cannot certify engineering')
    require(bool(eng.get('missing_reason')), 'engineering missing evidence must explain why')
    items=report['implementation']
    require(len(items)==1, f"{row['case_id']}: expected one executed record, got {len(items)}")
    item=items[0]
    require(isinstance(item, dict), 'implementation record must be an object')
    for key in ['case_id','expected','actual','status','missing_reason','execution_status']:
        require(key in item, f'missing report field {key}')
    require(item['case_id']==row['case_id'], 'case identity mismatch')
    require(item['expected'] is None, 'driver fabricated expectations')
    require(item['status']=='UNVERIFIED', 'driver fabricated verification')
    require(item['execution_status']==('REJECTED' if row['reject'] else 'SUCCESS'), 'execution status')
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
    good=dict(implementation=[dict(case_id=probe['case_id'],expected=None,
        actual=probe['expected'],status='UNVERIFIED',execution_status='SUCCESS',missing_reason=None)],
        engineering=dict(status='UNVERIFIED',eligible=False,missing_reason='no production evidence'))
    verify(probe,0,good)
    for broken in [dict(good,implementation=[]),dict(good,implementation=[{}]),
                   dict(good,implementation=[dict(good['implementation'][0],actual={})]),
                   dict(good,engineering=dict(status='PASS',eligible=True))]:
        try: verify(probe,0,broken)
        except AssertionError: pass
        else: raise AssertionError('aggregate failed to detect injected report fault')
    # Supplemental regressions do not change the frozen manifest or its oracle.
    import copy
    def regression(name, source, data, expected, reject=False):
        row=copy.deepcopy(next(r for r in rows if r['case_id']==source))
        row['case_id']=name
        row['request']['data'].update(data)
        row['expected']=expected
        row['reject']=reject
        rows.append(row)
    # balance_W[i] is the heat left at layer i's upper face, q_i - q_{i+1}; the top face
    # is the stack boundary, so it keeps nothing. global_balance_W is their sum, q_0 - q_last.
    # z=[0,1,3], k=[2,4], A=1: R=[0.5,0.5], q=[(304-301)/0.5,(301-300)/0.5]=[6,2],
    # balance=[6-2,0]=[4,0], global=4=6-2; boundary outward -6+2=-4 plus 4 left inside is 0.
    regression('review.series.discontinuous','series.1',dict(temperatures=[304,301,300]),
        dict(outward_W=[[-6,6],[-2,2]],balance_W=[4,0],global_balance_W=4))
    # z=[0,1,3,4], k=[2,4,1], A=1: R=[0.5,0.5,1], q=[6/0.5,2/0.5,1/1]=[12,4,1],
    # balance=[8,3,0], global=11=12-1; boundary outward -12+1=-11 plus 11 inside is 0.
    regression('review.series.three_layer','series.1',
        dict(z=[0,1,3,4],k=[2,4,1],material=['a','b','c'],cell_id=[10,20,30],
             temperatures=[310,304,302,301]),
        dict(outward_W=[[-12,12],[-4,4],[-1,1]],balance_W=[8,3,0],global_balance_W=11))
    regression('review.layer.wrap','subfaces',dict(left_layer=2**64-1,right_layer=0),
        dict(error_object='right_layer'),True)
    sweep=next(r['case_id'] for r in rows if r['case_id'].startswith('sweep.'))
    regression('review.sweep.gradient',sweep,dict(gradient=[-2,4,-8]),
        dict(q_W_m2=[2,-8,32],peak_K=304,peak_xyz=[[0,1,0]],delta_K=0))
    for name,changes in [('empty_binding',dict(binding={},candidate_binding={})),
                         ('negative_stage',{}),('missing_candidate_binding',{}),
                         ('nonstring_hardware',{})]:
        regression('review.cost.'+name,'cost.matched',changes,
            dict(cost_status='UNVERIFIED',retain_baseline=True))
        data=rows[-1]['request']['data']
        if name=='negative_stage': data['candidate']['stages']['solve']=-1
        if name=='missing_candidate_binding': del data['candidate_binding']
        if name=='nonstring_hardware':
            data['binding']['hardware']=1
            data['candidate_binding']['hardware']=1
    # A malformed stage or total is a stable, named rejection, not a library message.
    for side in ('baseline','candidate'):
        regression(f'review.cost.{side}.string_stage','cost.matched',{},
            dict(error_object=f'{side}.stages'),True)
        rows[-1]['request']['data'][side]['stages']['solve']='fast'
        regression(f'review.cost.{side}.string_total','cost.matched',{},
            dict(error_object=f'{side}.total_wall_s'),True)
        rows[-1]['request']['data'][side]['total_wall_s']='slow'
    # Each supplemental regression must exercise a distinct request.
    extra=[json.dumps(r['request'],sort_keys=True) for r in rows if r['case_id'].startswith('review.')]
    require(len(extra)==len(set(extra)),'duplicate supplemental regression payloads')
    for key, values in [('area_m2', [0, -1]), ('thickness_m', [0, -1]),
                        ('k', [[0], [-1], []]), ('tensor_diag', [[1, 0, 4], [1, -2, 4]])]:
        for index, value in enumerate(values):
            regression(f'review.domain.{key}.{index}', sweep, {key: value},
                       dict(error_object=key), True)
    regression('review.domain.overflow', sweep, dict(k=[1e308], area_m2=1e308),
               dict(error_object='k'), True)
    regression('review.subfaces.identity','subfaces',
        dict(left=[[0.25,1,0,1],[0,0.25,0,1]], cell_id=[13,10],
             right=[[0,1,0.5,1],[0,1,0,0.5]], right_cell_id=[21,20]),
        dict(area_m2=[0.75,0.25],coverage=[1,1],left_W=[-24,-8],
             right_W=[24,8],total_area_m2=1,global_balance_W=0))
    results=[]; start=time.monotonic(); exchanged=0
    for index,row in enumerate(rows):
        path=out/f'{index:03d}.request.json'
        # Expectations are never sent to the checker.
        request=dict(row['request'],case_id=row['case_id'])
        path.write_text(json.dumps(request,allow_nan=False)+'\n')
        tick=time.monotonic()
        stdout=''; stderr=''; code=None; report=None
        try:
            proc=subprocess.run([str(driver),str(path)],capture_output=True,text=True,timeout=5)
            stdout,stderr,code=proc.stdout,proc.stderr,proc.returncode
            report=json.loads(stdout)
            verify(row,code,report)
            failure=None
        except subprocess.TimeoutExpired as exc:
            stdout=exc.stdout or ''
            stderr=exc.stderr or ''
            if isinstance(stdout,bytes): stdout=stdout.decode(errors='replace')
            if isinstance(stderr,bytes): stderr=stderr.decode(errors='replace')
            failure=f'driver timeout after {exc.timeout}s'
        except (AssertionError,ValueError,OSError) as exc: failure=str(exc)
        exchanged+=path.stat().st_size+len(stdout.encode())+len(stderr.encode())
        (out/f'{index:03d}.stdout').write_text(stdout)
        (out/f'{index:03d}.stderr').write_text(stderr)
        result=dict(case_id=row['case_id'],expected=row['expected'],actual=report['implementation'][0]['actual'] if failure is None else stdout,
                    status='FAIL' if failure else 'PASS',missing_reason=failure,
                    exit_code=code,wall_s=time.monotonic()-tick)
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
