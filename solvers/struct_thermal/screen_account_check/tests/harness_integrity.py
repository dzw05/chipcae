"""Shared result contract and deliberate corruptions of the aggregation boundary."""
import copy


def inventory(required, observed):
    assert required and len(observed)==len(required) and len(set(observed))==len(observed)
    assert set(observed)==set(required), 'missing/unexecuted/duplicate case'


def validate_row(report, name, expected, diagnostic=None, engineering=False):
    from run_cases import exact
    assert report['eligible'] is False and report['retain_baseline'] is True
    assert report['solver_calls']==0
    rows=report['implementation']+report['engineering']
    ids=[r['case_id'] for r in rows]
    assert len(ids)==len(set(ids)), 'duplicate report row'
    matches=[r for r in rows if r['case_id']==name]
    assert len(matches)==1, 'missing report row'
    r=matches[0]
    assert {'case_id','expected','actual','status','missing_reason'} <= r.keys()
    assert exact(r['expected'],expected) and exact(r['actual'],expected)
    assert r in report['engineering' if engineering else 'implementation']
    assert r['status']==('UNVERIFIED' if engineering else 'FAIL' if diagnostic else 'PASS')
    if diagnostic: assert r.get('diagnostic')==diagnostic
    if engineering: assert r['missing_reason'] and r['owner']=='Zhiwei'


def self_checks():
    cases=['one','two']
    rejected=0
    for broken in [[],['one'],['one','one'],['one','three']]:
        try: inventory(cases,broken)
        except AssertionError: rejected+=1
    assert rejected==4
    row=dict(case_id='bad',expected='REJECT',actual='REJECT',status='FAIL',
             diagnostic='source.total',missing_reason='')
    base=dict(implementation=[row],engineering=[],eligible=False,retain_baseline=True,solver_calls=0)
    validate_row(base,'bad','REJECT','source.total')
    corruptions=[
        lambda r:r.update(implementation=[]),
        lambda r:r['implementation'][0].update(diagnostic='source.per_die'),
        lambda r:r['implementation'][0].pop('expected'),
        lambda r:r['implementation'][0].update(actual=0),
        lambda r:r['implementation'][0].update(status='PASS'),
        lambda r:r['engineering'].append(r['implementation'].pop()),
        lambda r:r['implementation'].append(copy.deepcopy(r['implementation'][0])),
    ]
    for corrupt in corruptions:
        report=copy.deepcopy(base); corrupt(report)
        try: validate_row(report,'bad','REJECT','source.total')
        except (AssertionError,KeyError): rejected+=1
    assert rejected==11, 'aggregator accepted corrupt evidence'
    print('PASS harness.integrity corruptions_rejected=11')
