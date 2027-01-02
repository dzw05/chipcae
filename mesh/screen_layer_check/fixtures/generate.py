"""SI synthetic vectors, independent rational oracle, no production imports."""
import copy
from fractions import Fraction as F
import itertools
import json
import math
from pathlib import Path
import struct
import sys


def exact(x):
    x = F(x)
    y = float(x)
    if F.from_float(y) != x:
        raise ValueError(f'not exact binary64: {x}')
    return y


def cases():
    rows = []
    def add(name, op, data, expected, reject=False):
        rows.append(dict(case_id=name, request=dict(schema='layer-check-test/1', operation=op,
                         data=data), expected=expected, reject=reject))
    series = dict(z=[0,1,3], k=[2,4], area=1, temperatures=[304,302,300],
                  reference_K=300, cell_id=[10,20], material=['a','b'])
    for sign in [1,-1]:
        d = copy.deepcopy(series)
        if sign < 0: d['temperatures'] = [300,302,304]
        r = F(1,2)+F(2,4)
        add(f'series.{sign}', 'series', d, dict(resistance_K_W=exact(r), interface_K=302,
            flow_W=exact(sign*4/r), layer_drop_K=[sign*2]*2,
            outward_W=[[-sign*4,sign*4]]*2, balance_W=[0,0], global_balance_W=0))
    add('affine','affine',dict(gradient=[2,4,8], tensor_diag=[1,2,4],reference_K=300,
        bounds=[0,1,0,1,0,1]),dict(q_W_m2=[-2,-8,-32],outward_W=[2,-2,8,-8,32,-32],global_balance_W=0))
    rects = [[x,x+.5,y,y+.5] for x,y in itertools.product([0,.5],repeat=2)]
    cover = dict(parent=[0,1,0,1],left=rects,right=[[0,1,0,1]],cell_id=[10,11,12,13],
                 right_cell_id=[20],left_layer=0,right_layer=1,z=[0,1,2],
                 left_K=304,right_K=312,k_left=4,k_right=4,reference_K=300)
    add('subfaces','interfaces',cover,dict(area_m2=[.25]*4,total_area_m2=1,coverage=[1]*4,
        left_W=[-8]*4,right_W=[8]*4,global_balance_W=0))
    for name in ['wrong_layer','missing_subface','duplicate_subface','equal_area_overlap_gap']:
        d=copy.deepcopy(cover)
        if name=='wrong_layer': d['right_layer']=0
        if name=='missing_subface': d['left'].pop()
        if name=='duplicate_subface': d['left'].append(d['left'][0])
        if name=='equal_area_overlap_gap': d['left'][3]=d['left'][0]
        add(name,'interfaces',d,dict(error_object='right_layer' if name=='wrong_layer' else 'left'),True)
    points=[list(p) for p in itertools.product([0,1],repeat=3)]
    temps=[300+2*x+4*y+8*z for x,y,z in points]
    samples=dict(points=points,baseline_K=temps,candidate_K=temps,baseline_cell_id=list(range(8)),
                 candidate_cell_id=list(reversed(range(8))),material_side=['a']*8,read_method=['analytic/1']*8)
    add('hotspot.alignment','compare',samples,dict(peak_K=314,peak_xyz=[[1,1,1]],delta_K=[0]*8))
    tied=copy.deepcopy(samples); tied.update(baseline_K=[300]*8,candidate_K=[300]*8)
    add('hotspot.ties','compare',tied,dict(peak_K=300,peak_xyz=points,delta_K=[0]*8))
    cells=[dict(ijk=[i,j,k],cv=(j*2+i)*4+k,dof=(j*2+i)*4+k,temperature_K=300+(j*2+i)*4+k,
                source_W=(j*2+i)*4+k,material=f'm{(j*2+i)*4+k}')
           for j in range(3) for i in range(2) for k in range(4)]
    add('index.2x3x4','structured',dict(shape=[2,3,4],cells=list(reversed(cells))),dict(cells=cells,cv_100=4,cv_010=8))
    for nx,ny,nz,t,k in itertools.product([2,4,8],[2,4,8],[2,4,8],[F(1,2),F(1,4)],[1,2,4]):
        r=t+t/k
        add(f'sweep.{nx}.{ny}.{nz}.{t}.{k}','sweep',dict(shape=[nx,ny,nz],thickness_m=exact(t),
            k=[1,k],area_m2=1,delta_K=exact(4*r),gradient=[2,4,8],tensor_diag=[1,2,4]),
            dict(resistance_K_W=exact(r),flow_W=4,q_W_m2=[-2,-8,-32],peak_K=314,peak_xyz=[[1,1,1]],delta_K=0))
    invalid=[('empty',{},'layers'),('missing_layer',{**series,'z':[]},'z'),
        ('missing_material',{**series,'material':[]},'material'),
        ('missing_reference',{k:v for k,v in series.items() if k!='reference_K'},'reference_K'),
        ('negative_volume',{**series,'area':-1},'area'),('overflow',dict(shape=[2**62,4,4]),'shape'),
        ('duplicate_key',dict(raw_json='{"reference_K":300,"reference_K":301}'),'reference_K'),
        ('bad_enum',dict(tensor_kind=2),'tensor_kind'),('case_enum',dict(read_method='Analytic/1'),'read_method'),
        ('illegal_reference',{**series,'cell_id':[10,10]},'cell_id'),
        ('nan',{**series,'area':'NaN'},'area'),('inf',{**series,'area':'Infinity'},'area'),
        ('non_bijective',dict(shape=[2,3,4],cv_dof=[0]*24),'cv_dof'),
        ('block_source',dict(block_id=[0],block_source_id=[0],input_block_id=[7]),'block_source_id')]
    for name,d,obj in invalid: add('invalid.'+name,'validate',d,dict(error_object=obj),True)
    for name in ['zero_power','empty_source_spot','empty_refinement']:
        add(name,'validate',dict(**series,source_W=[0,0],source_spots=[],refinements=[]),dict(cell_id=[10,20],geometry_retained=True))
    for op in ['<','<=']:
        for threshold in [1.,1e-12]:
            for tag,v in [('low',math.nextafter(threshold,0)),('equal',threshold),('high',math.nextafter(threshold,math.inf)),('negative',-threshold)]:
                add(f'gate.{op}.{threshold}.{tag}','gate',dict(operator=op,threshold=threshold,value=v,unit='synthetic-only'),
                    dict(status='PASS' if (v<threshold if op=='<' else v<=threshold) else 'FAIL'))
    add('engineering.missing_lock','dispatch',dict(lock=None),dict(error_object='lock'),True)
    for name in ['missing_integration','missing_signatures','missing_limits','conflict','known_violation']:
        add('engineering.'+name,'engineering',dict(evidence=name),dict(status='FAIL' if name=='known_violation' else 'UNVERIFIED',
            eligible=False,retain_baseline=True,owner='Zhiwei',provenance_required=True,conflict_both_required=name=='conflict'))
    stages=['import','mapping','assembly','solve','write','exit']
    b=dict(stages=dict.fromkeys(stages,2),total_wall_s=12,rss_B=1024,pss_B=512,exchange_B=256,calls=1,failed_wall_s=2)
    c=dict(stages=dict.fromkeys(stages,1),total_wall_s=6,rss_B=512,pss_B=256,exchange_B=128,calls=1,failed_wall_s=1)
    binding=dict(hardware='synthetic',threads=1,sha='test-sha',input='input',boundary='b',material='m',power='p',output='o')
    for name in ['matched','missing_exit','mismatch','no_benefit']:
        d=copy.deepcopy(c); cb=dict(binding)
        if name=='missing_exit': del d['stages']['exit']
        if name=='mismatch': cb['threads']=2
        if name=='no_benefit': d=copy.deepcopy(b)
        e=dict(eligible=False,retain_baseline=name!='matched',cost_status='PASS' if name=='matched' else 'UNVERIFIED')
        if name=='matched': e['delta']=dict(stages=dict.fromkeys(stages,-1),total_wall_s=-6,rss_B=-512,pss_B=-256,exchange_B=-128,calls=0,failed_wall_s=-1)
        add('cost.'+name,'cost',dict(baseline=b,candidate=d,binding=binding,candidate_binding=cb),e)
    values=[0.,-0.,.5,314.,2**-1022]
    add('serialization.f8','roundtrip',dict(values=values),dict(bits=[struct.pack('>d',v).hex() for v in values]))
    return rows


def render():
    return (json.dumps(cases(),sort_keys=True,indent=2,allow_nan=False)+'\n').encode()


if __name__=='__main__':
    Path(sys.argv[1]).write_bytes(render())
