"""Complete private array fixtures, independently constructed with rational arithmetic.

Version 2 requires all columns, rather than treating scalar historical probes as solves.
"""
import copy
from fractions import Fraction as F
import itertools
import json
from pathlib import Path
import subprocess
import tempfile
import time

from run_cases import exact


def fixture(nx=2, ny=1, nz=1):
    n = nx*ny*nz
    f = dict(schema='screen-account-fixture/2', case_id='arrays', requested_item='audit.complete',
             units=dict(length='m', power='W', temperature='K', conductivity='W/(m*K)'),
             axes=dict(x=list(range(nx+1)), y=list(range(ny+1)), z=list(range(nz+1))),
             layers=['L'], die_ids=['A'], tensor=[dict(kind=0, diag=[2, 2, 2])],
             blocks=[dict(block_id=0, source_id=-1, region=0, tensor=0,
                          die_id='A', layer='L', bounds=[0,nx,0,ny,0,nz])], cells=[], sources=[],
             source_parts=[], boundary_conditions=[dict(kind='insulated') for _ in range(6)],
             equation=dict(reference=300, precision='f8', order=['x-','x+','y-','y+','z-','z+'],
                           dof_cv=list(range(n)), cv_dof=list(range(n)), x=[0]*n, rhs=[0]*n,
                           gx_W_K=[0]*n, gy_W_K=[0]*n, gz_W_K=[0]*n, boundaries=[]))
    for j,i,k in itertools.product(range(ny),range(nx),range(nz)):
        c=(j*nx+i)*nz+k
        f['cells'].append(dict(cell_id=10+c*2, block_id=0, die_id='A', volume=1,
                               center=[float(F(2*i+1,2)),float(F(2*j+1,2)),float(F(2*k+1,2))], Q=0,T=300))
        for d,at,size,key in [(0,i,nx,'gx_W_K'),(1,j,ny,'gy_W_K'),(2,k,nz,'gz_W_K')]:
            if at+1<size:
                f['equation'][key][c]=2
        for side,at,size in [(1,i,nx),(2,i,nx),(3,j,ny),(4,j,ny),(5,k,nz),(6,k,nz)]:
            if at==(0 if side%2 else size-1):
                f['equation']['boundaries'].append(dict(cv=c,side=side,diag=0,rhs=0))
    return f


def vectors():
    out=[]
    def add(name, f, expected=0, diagnostic=None):
        out.append((name,copy.deepcopy(f),expected,diagnostic))
    f=fixture()
    add('constant',f)
    g=copy.deepcopy(f)
    g['cells'][1]['T']=302; g['equation']['x'][1]=2
    add('temperature_local',g,diagnostic='balance.local')
    # A solved linear field: G=2, x=[1,3], boundary B=4 and rhs=0/16.
    g=copy.deepcopy(f)
    for c,t in zip(g['cells'],[301,303]): c['T']=t
    g['equation']['x']=[1,3]
    g['boundary_conditions'][0]=dict(kind='dirichlet',temperature=300)
    g['boundary_conditions'][1]=dict(kind='dirichlet',temperature=304)
    for b in g['equation']['boundaries']:
        if b['side'] in [1,2]: b.update(diag=4,rhs=0 if b['side']==1 else 16)
    g['equation']['rhs']=[0,16]
    add('linear',g)
    # Select by side, independent of position in the enumeration.
    h=copy.deepcopy(g)
    next(b for b in h['equation']['boundaries'] if b['side']==2)['diag']=8
    add('boundary_tamper',h,diagnostic='operator.boundary')
    h=copy.deepcopy(g); h['equation']['x'][0]=2
    add('shift',h,diagnostic='validation.reference')
    h=copy.deepcopy(g); h['equation']['order']=['x+']*6
    add('order',h,diagnostic='operator.order')
    h=copy.deepcopy(g); h['equation']['gy_W_K'][0]=1
    add('g_exterior',h,diagnostic='operator.conductance')
    h=copy.deepcopy(g); h['equation']['rhs'][0]=1
    add('rhs',h,diagnostic='operator.rhs')
    # All three directions, z contiguous; all 24 CVs and face boundary entries.
    g=fixture(2,3,4); add('non_square',g)
    for key in ['gx_W_K','gy_W_K','gz_W_K']:
        h=copy.deepcopy(g); next_index=next(i for i,v in enumerate(h['equation'][key]) if v)
        h['equation'][key][next_index]=4
        add('tamper_'+key,h,diagnostic='operator.conductance')
    for name,code,edit in [
        ('block_overlap','validation.coverage',lambda f:f['blocks'].append(dict(f['blocks'][0],block_id=1))),
        ('block_gap','validation.coverage',lambda f:f['blocks'][0].update(bounds=[0,1,0,3,0,4])),
        ('block_order','identity',lambda f:f['blocks'][0].update(block_id=3)),
        ('tensor_enum','validation.material',lambda f:f['tensor'][0].update(kind=2)),
        ('fractional_id','validation.integer',lambda f:f['cells'][0].update(cell_id=.5)),
        ('negative_id','validation.integer',lambda f:f['cells'][0].update(cell_id=-1)),
        ('center','validation.geometry',lambda f:f['cells'][0].update(center=[0,0,0])),
        ('volume','validation.geometry',lambda f:f['cells'][0].update(volume=2)),
        ('shape','validation.shape',lambda f:f['equation']['gz_W_K'].pop()),
        ('inverse','validation.reference',lambda f:f['equation']['cv_dof'].__setitem__(1,0)),
        ('missing_layers','validation.layer',lambda f:f.pop('layers')),
        ('empty_cells','validation.cells',lambda f:f.update(cells=[])),
        ('wrong_units','UNIT_MISMATCH',lambda f:f['units'].update(power='w')),
    ]:
        h=copy.deepcopy(g); edit(h); add(name,h,diagnostic=code)
    # Source decomposition and eccentric geometry vs discrete load moments.
    g=fixture(1,1,1)
    g['sources']=[dict(source_id='S',die_id='A',kind='spot',power=1,bounds=[0,.5,0,1,0,1])]
    g['source_parts']=[dict(source=0,cv=0,volume=.5,power=1,geometry_moment=[.25,.5,.5],load_moment=[.5,.5,.5])]
    g['cells'][0].update(Q=1,T=301)
    g['equation'].update(x=[1],rhs=[1])
    # Loss 1 W through x+ via B=1, hA=4/3 (not exact): use Dirichlet instead,
    # half-cell G=4, difference 1/4 gives exactly 1 W.
    g['boundary_conditions'][1]=dict(kind='dirichlet',temperature=300.75)
    next(b for b in g['equation']['boundaries'] if b['side']==2).update(diag=4,rhs=3)
    g['equation']['rhs']=[4]
    add('eccentric',g)
    for name,code,edit in [
        ('missing_source','source.total',lambda f:f.update(sources=[])),
        ('missing_part','source.decomposition',lambda f:f.update(source_parts=[])),
        ('geometry_as_load','source.load_moment',lambda f:f['source_parts'][0].update(load_moment=[.25,.5,.5])),
        ('wrong_source_die','source.per_die',lambda f:f['sources'][0].update(die_id='a')),
        ('same_watts_wrong_cv','source.per_cv',lambda f:f['cells'][0].update(Q=2)),
        ('duplicate_part','identity',lambda f:f['source_parts'].append(copy.deepcopy(f['source_parts'][0]))),
    ]:
        h=copy.deepcopy(g); edit(h); add(name,h,diagnostic=code)
    # Robin series: two opposite exterior powers +4/-4 give zero source.
    g=fixture(1,1,1)
    g['cells'][0]['T']=301; g['equation']['x']=[1]
    g['boundary_conditions'][4]=dict(kind='dirichlet',temperature=300)
    g['boundary_conditions'][5]=dict(kind='robin',h=4,ambient=303)
    for b in g['equation']['boundaries']:
        if b['side']==5: b.update(diag=4,rhs=0)
        if b['side']==6: b.update(diag=2,rhs=6)
    g['equation']['rhs']=[6]
    add('robin',g)
    h=copy.deepcopy(g); h['face_outward']=[0,0,0,0,4,4]
    add('sign_flip',h,diagnostic='face.direction')
    # Independent all-axis linear fields. In each direction q=-4, exterior
    # power is q times the tangential area, which differs for this non-square grid.
    for d,axis in enumerate(['x','y','z']):
        g=fixture(2,3,4)
        for c in g['cells']: c['T']=float(F(300)+2*F(c['center'][d]))
        g['equation']['x']=[float(F(c['T'])-300) for c in g['cells']]
        g['boundary_conditions'][2*d]=dict(kind='dirichlet',temperature=300)
        g['boundary_conditions'][2*d+1]=dict(kind='dirichlet',temperature=300+2*g['axes'][axis][-1])
        for b in g['equation']['boundaries']:
            if b['side'] in [2*d+1,2*d+2]:
                b.update(diag=4,rhs=0 if b['side']==2*d+1 else 8*g['axes'][axis][-1])
        g['equation']['rhs']=[sum(b['rhs'] for b in g['equation']['boundaries'] if b['cv']==c) for c in range(24)]
        add('linear_'+axis,g)
    # Two independent sources occupying one die: swapping the actual deposited
    # columns preserves package watts and still fails per-CV accounting.
    g=fixture()
    for i,q in enumerate([2,6]):
        g['sources'].append(dict(source_id='S'+str(i),die_id='A',kind='spot',power=q,bounds=[i,i+1,0,1,0,1]))
        gm=[float(F(q)*F(2*i+1,2)),float(F(q,2)),float(F(q,2))]
        g['source_parts'].append(dict(source=i,cv=i,volume=1,power=q,geometry_moment=gm,load_moment=gm))
        g['cells'][i].update(Q=q,T=301)
    g['equation'].update(x=[1,1],rhs=[4,4])
    g['boundary_conditions'][0]=dict(kind='dirichlet',temperature=300.5)
    g['boundary_conditions'][1]=dict(kind='dirichlet',temperature=299.5)
    for b in g['equation']['boundaries']:
        if b['side']==1: b.update(diag=4,rhs=2)
        if b['side']==2: b.update(diag=4,rhs=-2)
    add('split_source',g)
    h=copy.deepcopy(g); h['cells'][0]['Q'],h['cells'][1]['Q']=6,2
    add('same_total_wrong_cv',h,diagnostic='source.per_cv')
    h=copy.deepcopy(g); h['internal_outward']=[4,4]
    add('mirrored_internal',h,diagnostic='face.jump')
    # Overlap union volume is 3/4; both independent 1 W loads count.
    g=fixture(1,1,1)
    for i,(lo,hi) in enumerate([(0,.5),(.25,.75)]):
        g['sources'].append(dict(source_id='S'+str(i),die_id='A',kind='spot',power=1,bounds=[lo,hi,0,1,0,1]))
        g['source_parts'].append(dict(source=i,cv=0,volume=.5,power=1,geometry_moment=[float((F(lo)+F(hi))/2),.5,.5],load_moment=[.5,.5,.5]))
    g['cells'][0].update(Q=2,T=301)
    g['equation'].update(x=[1],rhs=[4])
    g['boundary_conditions'][1]=dict(kind='dirichlet',temperature=300.5)
    next(b for b in g['equation']['boundaries'] if b['side']==2).update(diag=4,rhs=2)
    add('overlap',g)
    g=fixture(); g['native_exit']=9
    add('native_failure',g,diagnostic='validation.native_exit')
    g=fixture(); g['native_residual']=dict(rhs_norm=0,residual_norm=0)
    add('native_zero_rhs_unverified',g)
    g=fixture(); g['native_residual']=dict(rhs_norm=1e-300,residual_norm=5e-324)
    add('native_underflow_unverified',g)
    g=fixture(1,1,1)
    g['sources']=[dict(source_id='zero',die_id='A',kind='background',power=0,bounds=[0,1,0,1,0,1])]
    g['source_parts']=[dict(source=0,cv=0,volume=1,power=0,geometry_moment=[0,0,0],load_moment=[0,0,0])]
    add('zero_source_geometry',g)
    g=fixture(); g['cells'][0]['cell_id']=2**64-1
    add('integer_range',g,diagnostic='validation.integer')
    g=fixture(); g['cells'][0]['T']='NaN'
    add('nonfinite_field',g,diagnostic='validation.finite')
    g=fixture(); g['cells'][0]['volume']=0
    add('zero_volume',g,diagnostic='validation.volume')
    g=fixture()
    g['native_residual']=dict(roundtrip=[-0.0, 1.0000000000000002, 5e-324, 1.7976931348623157e308])
    add('native_f8_roundtrip',g)
    return out


def run(exe, completed=None):
    completed = [] if completed is None else completed
    cases=vectors(); ids=[x[0] for x in cases]
    required=json.loads(Path(__file__).with_name('required_arrays.json').read_text())
    assert set(ids)==set(required) and len(ids)==len(set(ids)), 'array inventory missing/duplicate'
    bad=fixture(); bad['blocks'][0]['source_id']=99
    cases.append(('regression.block_source_reference',bad,0,'validation.reference'))
    for name, temperature, width, diagnostic in [
        ('sum', 2.0**1023, 1, 'validation.finite'),
        ('product', 2.0**1023, 2, 'validation.finite'),
        ('finite', 2.0**1022, 1, None),
    ]:
        bad=fixture()
        bad['axes']['x']=[0,width,2*width]
        bad['equation'].update(reference=temperature, x=[0]*2, gx_W_K=[2/width,0])
        for i,c in enumerate(bad['cells']):
            c.update(T=temperature,volume=width,center=[(i+.5)*width,.5,.5])
        cases.append(('regression.mean_'+name,bad,0,diagnostic))
    from harness_integrity import validate_row
    failures=0
    wall_started=time.monotonic(); peak_rss=0; exchange_bytes=0
    with tempfile.TemporaryDirectory(prefix='account-arrays-') as directory:
        for name,f,expected,diagnostic in cases:
            f.update(case_id='arrays.'+name, reference_result='REJECT' if diagnostic else expected)
            path=Path(directory)/(name+'.json'); path.write_text(json.dumps(f,allow_nan=False))
            started=time.monotonic()
            try:
                p=subprocess.run([exe,str(path)],capture_output=True,text=True,timeout=5)
                report=json.loads(p.stdout)
                exchange_bytes+=path.stat().st_size+len(p.stdout.encode())+len(p.stderr.encode())
                peak_rss=max(peak_rss,report['cost']['self_peak_rss_bytes'])
                row=next(r for r in report['implementation'] if r['case_id']==f['case_id'])
                assert p.returncode==(1 if diagnostic else 0), (p.returncode,p.stdout)
                assert exact(row['expected'],f['reference_result'])
                assert exact(row['actual'],f['reference_result']),row
                assert row['status']==('FAIL' if diagnostic else 'PASS'),row
                if diagnostic: assert row['diagnostic']==diagnostic,row
                assert report['eligible'] is False and report['retain_baseline'] is True
                assert report['solver_calls']==0
                validate_row(report,f['case_id'],f['reference_result'],diagnostic)
                assert report['engineering'] and all(r['status']=='UNVERIFIED' for r in report['engineering'])
                if name.startswith('native_') and not diagnostic:
                    evidence=next(r for r in report['engineering'] if r['case_id']=='engineering.native_residual_zero_rhs_underflow')
                    assert exact(evidence['observed'],f['native_residual']) and evidence['status']=='UNVERIFIED', (evidence['observed'], f['native_residual'])
                assert report['cost']['cells']==len(f['cells'])
                assert report['cost']['self_peak_rss_bytes']>0
                assert report['cost']['exchange_bytes']==report['cost']['input_bytes']+len(p.stdout.encode())
                if not diagnostic:
                    q=report['quantities']
                    assert exact(q['cell_balance'],[0]*len(f['cells']))
                    assert exact(q['original_residual'],[0]*len(f['cells']))
                    assert len(q['faces'])==len(f['equation']['boundaries'])
                    if name=='regression.mean_finite':
                        assert exact(q['dies'][0]['mean'],2.0**1022)
                    if name=='linear': assert exact(q['side_power'],[4,-4,0,0,0,0])
                    if name=='constant':
                        assert all(face['outward']==0 and face['face_T']==300 for face in q['faces'])
                        assert all(face['out_lo']==0 and face['out_hi']==0 for face in q['internal_faces'])
                        assert q['dies'][0]['candidates']==[10,12]
                    if name=='robin':
                        face=next(face for face in q['faces'] if face['side']==6)
                        assert face['face_T']==302 and face['outward']==-4
                    if name=='eccentric':
                        assert exact(q['geometry_moment'],[.25,.5,.5])
                        assert exact(q['load_moment'],[.5,.5,.5])
                    if name=='split_source':
                        assert q['source_total']==8
                        assert exact(q['load_moment'],[10,4,4])
                    if name=='overlap':
                        assert q['source_total']==2 and exact(q['outside_volume'],[.25])
                print('PASS arrays.'+name)
            except (AssertionError,ValueError,KeyError,StopIteration,subprocess.TimeoutExpired) as e:
                failures+=1; print(f'FAIL arrays.{name}: {e}')
            finally:
                completed.append(name)
            print(f'COST arrays.{name} wall_s={time.monotonic()-started:.6f}')
    print(json.dumps(dict(arrays_executed=len(completed),arrays_failures=failures,skips=0,
                          wall_s=time.monotonic()-wall_started, self_peak_rss_bytes=peak_rss,
                          exchange_bytes=exchange_bytes, solver_calls=0,
                          production_cost='UNVERIFIED',tree_RSS_PSS='UNVERIFIED')))
    return failures
