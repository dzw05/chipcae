"""Verified rb1 inputs; pending registration never authorizes consumption."""
import hashlib
import json
import math
import re
from bisect import bisect_right
from pathlib import Path
import native_conv as c
from v2_conversion import _serialize_v2


def verified(path, digest):
    raw = c.read_file(Path(path))
    c.require(isinstance(digest,str) and re.fullmatch('[0-9a-f]{64}',digest), 'full sha256 required')
    c.require(hashlib.sha256(raw).hexdigest() == digest, 'sha256 mismatch: '+str(path))
    return raw


def signoff(state, digest):
    c.require(state in ('pending','signed'), 'invalid report_signoff')
    if state == 'pending': return '测点待签', False
    c.require(isinstance(digest,str) and re.fullmatch('[0-9a-f]{64}',digest), 'signed requires signoff sha256')
    return 'SIGNED', True


def locate_report(axes, point, lo, hi, material, silicon):
    c.require(len(point)==3 and all(math.isfinite(v) for v in point), 'invalid report point')
    for axis,(ax,v) in enumerate(zip(axes,point)):
        c.require(v not in ax, f'report point on grid face: axis={axis}, coordinate={v}')
    cell=[bisect_right(ax,v)-1 for ax,v in zip(axes,point)]
    c.require(all(l<=i<h for l,i,h in zip(lo,cell,hi)), 'report outside die')
    index=(cell[0]*(len(axes[1])-1)+cell[1])*(len(axes[2])-1)+cell[2]
    c.require(material[index]==silicon, 'report cell is not silicon')
    return index


def signed_candidate(registration, registration_sha256, signoff_file, signoff_sha256):
    c.require(signoff_file is not None, 'signed candidate requires signoff file')
    reg=verified(registration,registration_sha256).decode()
    signed=verified(signoff_file,signoff_sha256).decode()
    first=signed.splitlines()[0] if signed else ''
    c.require(re.match(r'^RESULT: PASS(?:$|[（\s])',first) is not None, 'signoff must start RESULT: PASS')
    c.require(registration_sha256 in signed, 'signoff candidate digest binding')
    rows=[line for line in reg.splitlines() if re.match(r'^\|\s*C01\s*\|',line)]
    c.require(len(rows)==1,'expected one C01 row')
    columns=[v.strip() for v in rows[0].split('|')[1:-1]]
    c.require(len(columns)==6,'invalid C01 columns')
    literals=columns[3:6]
    c.require('C01' in first,'signoff must select C01')
    match=re.search(r'C01：x=([-\d.eE]+)，y=([-\d.eE]+)，z=([-\d.eE]+) m',first)
    c.require(match is not None and list(match.groups())==literals,'signed coordinate mismatch')
    point=list(map(float,literals))
    c.require(all(math.isfinite(v) for v in point),'nonfinite C01')
    return point


def convert_rb1(prefix, fields, *, assembly, conditions, stable_ids, registration,
                assembly_sha256, conditions_sha256, stable_ids_sha256, registration_sha256,
                report_signoff='pending', signoff_file=None, signoff_sha256=None):
    status, consumable=signoff(report_signoff,signoff_sha256)
    if consumable:
        c.require(signoff_file is not None,'signed requires signoff file')
        verified(signoff_file,signoff_sha256)
    a=json.loads(verified(assembly,assembly_sha256),object_pairs_hook=c.reject_duplicate_keys)
    d=json.loads(verified(conditions,conditions_sha256),object_pairs_hook=c.reject_duplicate_keys)
    ids=verified(stable_ids,stable_ids_sha256).decode()
    reg=verified(registration,registration_sha256).decode()
    c.require(a.get('schema')=='chipcae.rb1-assembly/1' and a.get('units')=='m','assembly schema/units')
    c.require(d.get('schema')=='chipcae.thermal-conditions/1' and d.get('profile')=='rb1_first_run','conditions profile')
    c.require(d.get('assembly',{}).get('sha256')==assembly_sha256,'conditions assembly binding')
    for value in ('host_si','silicon','host_si.src.-z.1'):
        c.require(value in ids,'stable identity: '+value)
    if re.search(r'^\|\s*C01\s*\|',reg,re.MULTILINE):
        c.require(report_signoff=='signed','r4 candidate requires signed signoff')
        point=signed_candidate(registration,registration_sha256,signoff_file,signoff_sha256)
    else:
        for value in (assembly_sha256,conditions_sha256,'host_si','silicon','host_si.src.-z.1'):
            c.require(value in reg,'registration binding: '+value)
        c.require('最终装配坐标系' in reg and '+z' in reg and 'lid' in reg and '米（m）' in reg,'registration units/axes')
        match=re.search(r'坐标：x = ([-\d.eE]+) m，y = ([-\d.eE]+) m，z = ([-\d.eE]+) m',reg)
        c.require(match is not None,'registration coordinate definition')
        point=list(map(float,match.groups()))
    prefix,info=c.assemble_synthetic(prefix,fields,a,Path(assembly))
    dims=[fields[n]['value'] for n in ('nx','ny','nz')]
    axes=[[fields[f'{v}[{i}]']['value'] for i in range(n+1)] for v,n in zip('xyz',dims)]
    bodies=info['world_bodies']
    b=next(b for b in bodies if b['id']=='host_si')
    c.require(b['role']=='silicon','host_si must be silicon')
    lo=[ax.index(v) for ax,v in zip(axes,b['lo'])]; hi=[ax.index(v) for ax,v in zip(axes,b['hi'])]
    material=[fields[f'material[{i}]']['value'] for i in range(math.prod(dims))]
    silicon=info['body_material_ids']['host_si']
    report=locate_report(axes,point,lo,hi,material,silicon)
    cell=[bisect_right(ax,v)-1 for ax,v in zip(axes,point)]
    edges=[[ax[i],ax[i+1]] for ax,i in zip(axes,cell)]
    distances=[d for v,(l,h) in zip(point,edges) for d in (v-l,h-v)]
    if re.search(r'^\|\s*C01\s*\|',reg,re.MULTILINE):
        c.require(min(distances)>1e-9,'C01 distance must exceed 1e-9 m')
    area=(b['hi'][0]-b['lo'][0])*(b['hi'][1]-b['lo'][1])
    c.require(abs(area-5.76e-4)<1e-15,'approved source area mismatch')
    data=dict(bodies=[dict(id='host_si',lo_m=b['lo'],hi_m=b['hi'])],
        dies=[dict(id='host_si',body_id='host_si',lo=lo,hi=hi,report_cell=report)],
        boundaries=[dict(kind='adiabatic') for _ in range(5)]+[dict(kind='convective',ambient_K=298.15,h_W_m2K=1000)],
        sources=[],surface_sources=[dict(source_id='host_si.src.-z.1',target_die_id='host_si',face='zmin',lo_m=b['lo'],hi_m=[*b['hi'][:2],b['lo'][2]],watts=30)])
    return _serialize_v2(prefix,fields,data),dict(status=status,consumable_native=consumable,report_cell=report,report_point_m=point,report_ijk=cell,cell_edges_m=edges,distances_m=distances,min_distance_m=min(distances),material='silicon',material_id=silicon,die_id='host_si',A_run_binding='UNVERIFIED',inputs=dict(assembly=assembly_sha256,conditions=conditions_sha256,stable_ids=stable_ids_sha256,registration=registration_sha256),signoff_sha256=signoff_sha256)
