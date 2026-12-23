"""CLI failures must emit the complete report and retain resource costs."""
import json
from pathlib import Path
import subprocess
import tempfile


def run(exe, completed=None):
    completed = [] if completed is None else completed
    failed=0
    with tempfile.TemporaryDirectory(prefix='account-io-') as directory:
        root=Path(directory)
        malformed=root/'malformed.json'; malformed.write_text('{')
        nonfinite=root/'nonfinite.json'; nonfinite.write_text('{"T":1e999}')
        link=root/'link.json'; link.symlink_to(malformed)
        inputs=[('no_arg',[]),('missing',[str(root/'missing.json')]),
                ('directory',[str(root)]),('symlink',[str(link)]),
                ('malformed',[str(malformed)]),('nonfinite',[str(nonfinite)])]
        for name,args in inputs:
            try:
                p=subprocess.run([exe]+args,text=True,capture_output=True,timeout=5)
                report=json.loads(p.stdout)
                assert p.returncode==1
                row=report['implementation'][0]
                assert set(['case_id','expected','actual','status','missing_reason'])<=row.keys()
                assert row['case_id']=='parse' and row['diagnostic']=='validation.parse'
                assert row['actual']=='REJECT' and row['status']=='FAIL' and row['missing_reason']
                assert report['engineering'] and all(r['status']=='UNVERIFIED' for r in report['engineering'])
                assert report['eligible'] is False and report['retain_baseline'] is True
                cost=report['cost']
                assert cost['solver_calls']==0 and cost['failed'] is True
                assert cost['self_peak_rss_bytes']>0 and cost['wall_s']>0
                assert cost['exchange_bytes']==cost['input_bytes']+len(p.stdout.encode())
                print('PASS io.'+name)
            except (AssertionError,ValueError,KeyError,subprocess.TimeoutExpired) as e:
                failed+=1; print(f'FAIL io.{name}: {e}')
            finally:
                completed.append(name)
    print(json.dumps(dict(io_executed=len(completed),io_failures=failed,skips=0)))
    return failed
