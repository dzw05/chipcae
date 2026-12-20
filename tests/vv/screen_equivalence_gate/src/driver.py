"""Explicit task execution and read-only scoring CLI."""
import argparse
import json
from pathlib import Path
import resource
import time
from contracts import strict_json, load_locks
from reference import solve_reference
from score import score_suite


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('command',choices=['self-test','reference','score'])
    parser.add_argument('--task',type=Path)
    parser.add_argument('--evidence',type=Path)
    parser.add_argument('--locks',type=Path)
    parser.add_argument('--out',required=True,type=Path)
    args=parser.parse_args()
    if args.command=='self-test':
        import runpy,sys
        sys.argv=[str(Path(__file__)), '--out',str(args.out)]
        runpy.run_path(str(Path(__file__).parents[1]/'tests'/'acceptance.py'),run_name='__main__')
        return
    start=time.monotonic()
    source=args.task if args.command=='reference' else args.evidence
    request=strict_json(source.read_text())
    if args.command=='reference':
        result=solve_reference(request)
    else:
        lock=load_locks(strict_json(args.locks.read_text())) if args.locks else dict(dispatch=False)
        result=score_suite(request)
        result['lock']=lock
        result['missing_signoff'] = True
        if result['status'] not in ('FAIL', 'CONFLICT'):
            result['status']='UNVERIFIED'
        result['exit_code']=1 if result['status']=='FAIL' else 2
    result.update(wall_seconds=time.monotonic()-start,peak_rss_kib=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,exchange_bytes=source.stat().st_size,product_resource_gate_claimed=False)
    args.out.parent.mkdir(parents=True,exist_ok=True)
    args.out.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n')
    return result.get('exit_code',2)


if __name__=='__main__':
    raise SystemExit(main())
