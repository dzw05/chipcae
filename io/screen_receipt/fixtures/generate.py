"""Public synthetic data only; independent expectations, never codec output."""
import copy
import itertools
import struct

ATTACHMENTS = ['artifacts/audit.h5', 'artifacts/field.vtkhdf', 'artifacts/model.json']


def descriptor(path, dtype, shape, data):
    return dict(path=path, dtype=dtype, shape=shape, data=data)


def structured(case):
    axes = [[0, 80e-6, 160e-6, 240e-6, 320e-6],
            [0, 80e-6, 160e-6, 240e-6], [0, 40e-6, 80e-6]]
    cells, source_rows, points, connectivity = [], [], [], []
    nx, ny, nz = [len(a)-1 for a in axes]
    for j, i, k in itertools.product(range(ny), range(nx), range(nz)):
        bounds = [(axes[d][n], axes[d][n+1]) for d, n in enumerate((i,j,k))]
        center = [(a+b)/2 for a,b in bounds]
        volume = (bounds[0][1]-bounds[0][0])*(bounds[1][1]-bounds[1][0])*(bounds[2][1]-bounds[2][0])
        die = next((d for d in case['dies'] if k == 1 and
                    d['rect_um'][0] <= center[0]*1e6 < d['rect_um'][2] and
                    d['rect_um'][1] <= center[1]*1e6 < d['rect_um'][3]), None)
        power, moment = 0., [0., 0., 0.]
        if die:
            rect = die['rect_um']
            die_volume = (rect[2]-rect[0])*(rect[3]-rect[1])*40e-18
            background = die['power_W']-sum(s['power_W'] for s in die['spots'])
            portions = [(None, background*volume/die_volume, center, volume)]
            for spot in die['spots']:
                s = spot['rect_um']
                intersection = [(max(bounds[d][0],s[d]*1e-6),
                                 min(bounds[d][1],s[d+2]*1e-6)) for d in range(2)]
                if all(b>a for a,b in intersection):
                    v = (intersection[0][1]-intersection[0][0])*(intersection[1][1]-intersection[1][0])*40e-6
                    sv = (s[2]-s[0])*(s[3]-s[1])*40e-18
                    portions.append((spot['spot_id'],spot['power_W']*v/sv,
                                     [(a+b)/2 for a,b in intersection]+[center[2]], v))
            for spot_id, p, centroid, v in portions:
                row = dict(die_id=die['die_id'],spot_id=spot_id,cv_id=len(cells),
                           volume_m3=v,power_W=p,centroid_m=centroid,
                           geometry_moment_Wm=[p*x for x in centroid],
                           load_moment_Wm=[p*x for x in center])
                source_rows.append(row)
                power += p
                moment = [a+b for a,b in zip(moment,row['load_moment_Wm'])]
        # Deliberately tied temperatures: sorting must keep every CV, including D2.
        cell = dict(cv_id=len(cells),xyz_m=center,bounds_m=bounds,volume_m3=volume,source_W=power,
                    moment_Wm=moment,die_id=die['die_id'] if die else None,
                    T_cell_K=308.15 + (1 if k else 0))
        cells.append(cell)
        base = len(points)
        for xi,yi,zi in ((0,0,0),(1,0,0),(1,1,0),(0,1,0),
                         (0,0,1),(1,0,1),(1,1,1),(0,1,1)):
            points.append([bounds[0][xi],bounds[1][yi],bounds[2][zi]])
        connectivity.extend(range(base,base+8))
    count=len(cells)
    field=[descriptor('/VTKHDF/NumberOfPoints','i8',[1],[len(points)]),
           descriptor('/VTKHDF/NumberOfCells','i8',[1],[count]),
           descriptor('/VTKHDF/NumberOfConnectivityIds','i8',[1],[8*count]),
           descriptor('/VTKHDF/Points','f8',[len(points),3],sum(points,[])),
           descriptor('/VTKHDF/Connectivity','i8',[8*count],connectivity),
           descriptor('/VTKHDF/Offsets','i8',[count+1],list(range(0,8*count+1,8))),
           descriptor('/VTKHDF/Types','u1',[count],[12]*count)]
    for key,dtype,data in (
        ('elem_gid','i8',list(range(count))),('subcell','i8',[0]*count),
        ('cv_id','i8',list(range(count))),
        ('native_region_id','i8',[0 if c['die_id'] is None else int(c['die_id'][1:]) for c in cells]),
        ('volume_m3','f8',[c['volume_m3'] for c in cells]),
        ('T_cell_K','f8',[c['T_cell_K'] for c in cells])):
        field.append(descriptor('/VTKHDF/CellData/'+key,dtype,[count],data))
    audit=[descriptor('/struct/'+a+'_m','f8',[len(v)],v) for a,v in zip('xyz',axes)]
    for key in ('cv_dof','dof_cv'):
        audit.append(descriptor('/struct/'+key,'i8',[count],list(range(count))))
    for key in ('volume_m3','T_cell_K','source_W'):
        audit.append(descriptor('/cv/'+key,'f8',[count],[c[key] for c in cells]))
    audit.append(descriptor('/cv/centroid_m','f8',[count,3],sum([c['xyz_m'] for c in cells],[])))
    return dict(axes=axes,cells=cells,source_rows=source_rows,field=field,audit=audit)


def model_payload(vectors):
    return dict(selection=copy.deepcopy(vectors['preview_snapshot']['selection']),
                material_blocks=[],material_evidence=None,
                temperature_kind='absolute_K',ambient_C=35.,stress_free_C=25.,datum_K=10.,
                skipped_refinements=[],simplifications=['synthetic scalar fixture'],
                reuse=[dict(object='operator',dependency_hash='c'*64,planned='unknown',
                            actual='unknown',extent='unknown',reuse_from=None,
                            reason='not observed')])


def record(index):
    """Independent scale oracle; total order includes every tie and full probe key."""
    return dict(cv_id=index,die_id='D1' if index%2 == 0 else 'D2',
                material_side='die',read_method='cv-cell/1',
                xyz_um=[index%100,(index//100)%100,index//10000],
                temperature_C=35.+(index%7)/8,origins=['fixed','previous'])


def f8_bytes(values):
    return b''.join(struct.pack('<d',v) for v in values)


def originals(ctx, raw, command_hash):
    """Build a single synthetic native attempt independently of either codec call."""
    import hashlib
    import json

    def digest(text):
        return hashlib.sha256(text.encode()).hexdigest()

    cmd = ctx['submit_without_case']
    sel = ctx['preview_snapshot']['selection']
    mode = 'synthetic-functional-only'
    version = dict(kernel=mode, method_version='1', commit='unverified', exe_sha256=digest(mode))
    attempt = dict(attempt_id='A1', attempt_no=1, generation='G1', run_id='fixture-run')
    process = dict(process_instance='fixture-process', pid=1234)
    binding = {k: cmd[k] for k in ('schema', 'project_id', 'task_id', 'design_id',
                                  'request_id', 'input_hash')}
    binding.update(attempt, command_hash=command_hash)
    intent = json.dumps(dict(binding, event='call_intent', time_utc='2026-01-01T00:00:00Z'))
    start = json.dumps(dict(binding, **process, event='native_solve_started',
                            time_utc='2026-01-01T00:00:01Z',
                            intent_sha256=digest(intent), solver_version=version))
    synced = json.dumps(dict(schema=cmd['schema'], attempt_id='A1', generation='G1',
                             start_sha256=digest(start), **process))
    request = {k: cmd[k] for k in ('budget', 'capability_version', 'checker_lock_sha256',
                                  'preview_sha256', 'probes')}
    requirements = {k: sel[k] for k in ('method', 'method_version', 'selection_constraints')}
    requirements['metrics'] = json.loads(raw)['metrics']
    request.update(binding=dict(binding, source_hash=cmd['source_hash'], physics_hash=cmd['physics_hash']),
                   process_instance=process['process_instance'], case_sha256=digest(raw),
                   intent_sha256=digest(intent), preview_snapshot=ctx['preview_snapshot'],
                   requirements=requirements)
    return dict(attempt, **process, native_version=mode, model_id='M01', native_calls=1,
                case=raw, intent=intent, start=start, synced=synced, request=json.dumps(request),
                solver_version=version)
