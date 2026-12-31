"""Synthetic-only v2 serializer. No real identity or condition defaults."""
import math
import re

FACES = ('xmin','xmax','ymin','ymax','zmin','zmax')


def convert_v2(prefix, fields, data):
    if data.get("profile") != "synthetic":
        raise ValueError("$.profile (only synthetic fixtures authorized)")
    return _serialize_v2(prefix, fields, data)


def _serialize_v2(prefix, fields, data):
    def check(ok, path):
        if not ok:
            raise ValueError(f'{path}: missing, UNKNOWN, invalid or conflicting value')
    def get(obj, key, path):
        v = obj.get(key)
        check(v is not None and v != 'UNKNOWN', path+'.'+key)
        return v
    def ident(obj, key, path):
        v = get(obj,key,path)
        check(isinstance(v,str) and re.fullmatch(r'[A-Za-z0-9_.-]{1,96}',v),path+'.'+key)
        return v
    def number(obj,key,path,positive=False):
        v=get(obj,key,path)
        check(type(v) in (int,float) and math.isfinite(v) and (v>0 if positive else v>=0),path+'.'+key)
        return v
    def triple(obj,key,path,integer=False):
        v=get(obj,key,path)
        check(isinstance(v,list) and len(v)==3,path+'.'+key)
        check(all(type(x) is int and x>=0 for x in v) if integer else
              all(type(x) in (int,float) and math.isfinite(x) for x in v),path+'.'+key)
        return v
    def inventory(key):
        v=get(data,key,'$')
        check(isinstance(v,list), '$.'+key)
        check(all(isinstance(x,dict) for x in v),'$.'+key)
        return v
    dims=[fields[a]['value'] for a in ('nx','ny','nz')]
    axes=[[fields[f'{a}[{i}]']['value'] for i in range(n+1)] for a,n in zip('xyz',dims)]
    bodies={}
    for i,b in enumerate(inventory('bodies')):
        path=f'$.bodies[{i}]'; bid=ident(b,'id',path)
        check(bid not in bodies,path+'.id')
        lo=triple(b,'lo_m',path); hi=triple(b,'hi_m',path)
        check(all(l<h for l,h in zip(lo,hi)),path+'.lo_m/hi_m')
        bodies[bid]=(lo,hi)
    dies={}; used=set(); die_tokens=[]
    for i,d in enumerate(inventory('dies')):
        path=f'$.dies[{i}]'; did=ident(d,'id',path); bid=ident(d,'body_id',path)
        check(did not in dies,path+'.id'); check(bid in bodies and bid not in used,path+'.body_id'); used.add(bid)
        lo=triple(d,'lo',path,True); hi=triple(d,'hi',path,True)
        check(all(l<h<=n for l,h,n in zip(lo,hi,dims)),path+'.lo/hi')
        check(([axes[a][lo[a]] for a in range(3)],[axes[a][hi[a]] for a in range(3)])==bodies[bid],path+'.body_id geometry')
        report=get(d,'report_cell',path)
        check(type(report) is int and 0<=report<math.prod(dims),path+'.report_cell')
        cell=[report//(dims[1]*dims[2]),report//dims[2]%dims[1],report%dims[2]]
        check(all(l<=c<h for l,c,h in zip(lo,cell,hi)),path+'.report_cell')
        check(all(not all(lo[a]<other[1][a] and other[0][a]<hi[a] for a in range(3)) for other in dies.values()),path+'.lo/hi overlap')
        dies[did]=(lo,hi); die_tokens.extend([did,*lo,*hi,report])
    check(0<len(dies)<=min(4096,math.prod(dims)),'$.dies')
    out=['chipcae.native-input/2',prefix,'explicit6']; anchored=False
    boundaries=inventory('boundaries'); check(len(boundaries)==6,'$.boundaries')
    for i,b in enumerate(boundaries):
        path=f'$.boundaries[{i}]'; kind=get(b,'kind',path)
        check(kind in ('adiabatic','fixed','convective'),path+'.kind'); out.extend([FACES[i],kind])
        if kind!='adiabatic':
            key='temperature_K' if kind=='fixed' else 'ambient_K'
            out.append(number(b,key,path,True)); anchored=True
        if kind=='convective': out.append(number(b,'h_W_m2K',path,True))
    check(anchored,'$.boundaries all adiabatic')
    ids=set(); rectangles=set(); remaining=25000000
    for key in ('sources','surface_sources'):
        sources=inventory(key); check(len(ids)+len(sources)<=100000,'$.'+key)
        out.append(len(sources))
        for i,s in enumerate(sources):
            path=f'$.{key}[{i}]'; sid=ident(s,'source_id',path)
            check(sid not in ids,path+'.source_id'); ids.add(sid)
            target=ident(s,'target_die_id',path); check(target in dies,path+'.target_die_id')
            lo=triple(s,'lo_m',path); hi=triple(s,'hi_m',path)
            surface=key=='surface_sources'; face=None; normal=-1
            if surface:
                face=get(s,'face',path); check(face in FACES,path+'.face'); normal=FACES.index(face)//2
            measure=1; count=1
            for a in range(3):
                if a==normal:
                    plane=axes[a][dies[target][FACES.index(face)%2][a]]
                    check(lo[a]==hi[a]==plane,path+'.lo_m/hi_m face')
                else:
                    lower,upper=(axes[a][dies[target][0][a]],axes[a][dies[target][1][a]]) if surface else (axes[a][0],axes[a][-1])
                    check(lower<=lo[a]<hi[a]<=upper,path+'.lo_m/hi_m')
                    measure*=hi[a]-lo[a]
                    count*=sum(l<hi[a] and h>lo[a] for l,h in zip(axes[a],axes[a][1:]))
            watts=number(s,'watts',path,surface)
            check(measure>0 and math.isfinite(measure) and math.isfinite(watts/measure) and (watts==0 or watts/measure>0),path+'.watts geometry density')
            remaining-=count; check(remaining>=0,path+'.lo_m/hi_m intersection budget')
            if surface:
                rectangle=(target,face,tuple(lo),tuple(hi)); check(rectangle not in rectangles,path+'.lo_m/hi_m duplicate rectangle'); rectangles.add(rectangle)
            out.extend([sid,target]);
            if surface: out.append(face)
            out.extend([*lo,*hi,watts])
    out.extend([len(dies),*die_tokens])
    text=' '.join(str(v) for v in out)
    check(len(text.encode('ascii'))*2+4096<=8*1024*1024,'v2 handoff 8 MiB budget')
    return text
