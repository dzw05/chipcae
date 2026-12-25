"""Synthetic *internal port* fixtures. Never reads reader output or writes expected vectors."""
import copy
import hashlib
import json
import math
from pathlib import Path

import h5py
import numpy as np
from fixture_model import preimages, signature


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda: f.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def write_json(path, obj):
    path.write_text(json.dumps(obj, ensure_ascii=False, separators=(',', ':')) + '\n')


def generate(spec, root):
    root.mkdir(parents=True, exist_ok=True)
    artifacts = root / 'artifacts'
    artifacts.mkdir(exist_ok=True)
    nx, ny, nz = spec['dimensions']
    count = nx * ny * nz
    axes, selection, native, definition, preview = preimages(spec)
    binding = {k: v for k, v in spec['binding'].items()
               if k not in ('result_id', 'die_id', 'material_side', 'read_method')}
    binding.update(process_instance='process-1', input_hash='3'*64, model_id='model-1',
                   model_hash=signature('model', definition),
                   preview_sha256=spec['confirmed_preview_sha256'], checker_lock_sha256='6'*64)
    model = dict(schema='screen-model/1', binding=binding, selection=selection,
                 native=native, definition=definition)
    # The port vectors isolate N3 display/IO; B's synthetic publication context is injected.
    # They are not complete N0 numerical/publication evidence and cannot authorize a solve.
    write_json(artifacts / 'model.json', model)
    with h5py.File(artifacts / 'audit.h5', 'w') as f:
        f.attrs['schema'] = 'screen-audit/1'
        for k, v in binding.items():
            f.attrs[k] = v
        for d, axis in zip('xyz', axes):
            f.create_dataset(f'struct/{d}_m', data=axis, dtype='<f8')
        for name, dtype in [('T_cell_K','<f8'), ('native_region_id','<i8'),
                            ('volume_m3','<f8')]:
            f.create_dataset('cv/'+name, shape=(count,), dtype=dtype, chunks=True)
        for name in ('cv_dof', 'dof_cv'):
            f.create_dataset('struct/'+name, shape=(count,), dtype='<i8', chunks=True)
        for begin in range(0, count, 65536):
            end = min(begin+65536, count)
            c = np.arange(begin, end, dtype=np.int64)
            f['cv/T_cell_K'][begin:end] = 300 + (c % 24)/4
            f['cv/native_region_id'][begin:end] = np.where((c//nz) % nx < nx//2, 7, 9)
            i, j, k = (c//nz) % nx, c//(nx*nz), c % nz
            volume = (np.diff(axes[0])[i] * np.diff(axes[1])[j] * np.diff(axes[2])[k])
            f['cv/volume_m3'][begin:end] = volume
            f['struct/cv_dof'][begin:end] = c
            f['struct/dof_cv'][begin:end] = c
    with h5py.File(artifacts / 'field.vtkhdf', 'w') as f:
        g = f.create_group('VTKHDF')
        # VTKHDF Type is a fixed-width ASCII attribute (also required by legacy IO).
        g.attrs['Type'] = np.bytes_('UnstructuredGrid')
        g.attrs['Version'] = np.array([2, 8], dtype='<i4')
        for k, v in binding.items():
            g.attrs[k] = v
        for name, dtype in [('cv_id','<i8'), ('elem_gid','<i8'), ('subcell','<i8'),
                            ('native_region_id','<i8'), ('volume_m3','<f8'), ('T_cell_K','<f8')]:
            g.create_dataset('CellData/'+name, shape=(count,), dtype=dtype, chunks=True)
        points = (nx+1)*(ny+1)*(nz+1)
        g.create_dataset('NumberOfPoints', data=[points], dtype='<i8')
        g.create_dataset('NumberOfCells', data=[count], dtype='<i8')
        g.create_dataset('NumberOfConnectivityIds', data=[8*count], dtype='<i8')
        g.create_dataset('Points', shape=(points, 3), dtype='<f8', chunks=True)
        g.create_dataset('Connectivity', shape=(8*count,), dtype='<i8', chunks=True)
        g.create_dataset('Offsets', data=np.arange(count+1, dtype='<i8')*8)
        g.create_dataset('Types', shape=(count,), dtype='u1', fillvalue=12)
        for begin in range(0, points, 65536):
            end = min(begin+65536, points)
            p = np.arange(begin, end, dtype=np.int64)
            i, j, k = (p//(nz+1)) % (nx+1), p//((nx+1)*(nz+1)), p % (nz+1)
            g['Points'][begin:end] = np.column_stack([np.asarray(axes[0])[i],
                                                     np.asarray(axes[1])[j],
                                                     np.asarray(axes[2])[k]])
        # Reversed field rows deliberately require a cv_id join, not incidental order.
        for begin in range(0, count, 65536):
            end = min(begin+65536, count)
            cv = np.arange(count-1-begin, count-1-end, -1, dtype=np.int64)
            g['CellData/cv_id'][begin:end] = cv
            g['CellData/elem_gid'][begin:end] = np.arange(begin, end)
            g['CellData/subcell'][begin:end] = 0
            g['CellData/native_region_id'][begin:end] = np.where((cv//nz) % nx < nx//2, 7, 9)
            g['CellData/T_cell_K'][begin:end] = 300 + (cv % 24)/4
            i, j, k = (cv//nz) % nx, cv//(nx*nz), cv % nz
            g['CellData/volume_m3'][begin:end] = (np.diff(axes[0])[i]*np.diff(axes[1])[j]*np.diff(axes[2])[k])
            base = (j*(nx+1)+i)*(nz+1)+k
            dx, dy = nz+1, (nx+1)*(nz+1)
            g['Connectivity'][8*begin:8*end] = np.column_stack(
                [base, base+dx, base+dx+dy, base+dy,
                 base+1, base+dx+1, base+dx+dy+1, base+dy+1]).reshape(-1)

    files = [dict(name='artifacts/'+n, path='artifacts/'+n,
                  bytes=(artifacts/n).stat().st_size, sha256=digest(artifacts/n))
             for n in ('audit.h5', 'field.vtkhdf', 'model.json')]
    # session_id is internal publication/live-port context, NEVER an attachment key.
    publication = dict(result_id=spec['binding']['result_id'], binding=binding,
                       files=files, dies=spec['dies'], summary=spec['summary'],
                       session_id='session-current', published=True)
    write_json(root/'publication.json', publication)
    write_json(root/'preview.json', preview)
    write_json(root/'trusted.json', dict(binding=spec['binding'], confirmed_preview_sha256=spec['confirmed_preview_sha256']))
    return root


def mutate(root, name):
    publication = json.loads((root/'publication.json').read_text())
    model_path = root/'artifacts/model.json'
    model = json.loads(model_path.read_text())
    audit = root/'artifacts/audit.h5'
    field = root/'artifacts/field.vtkhdf'
    if name in ('definition_selection_binding', 'definition_native_binding', 'preview_selection'):
        if name == 'preview_selection':
            model['selection']['settings']['iteration_limit'] = 101
            model['binding']['selection_mesh_sig'] = signature('selection', model['selection'])
            model['definition']['selection_mesh_sig'] = model['binding']['selection_mesh_sig']
            trusted_path = root/'trusted.json'
            trusted = json.loads(trusted_path.read_text())
            trusted['binding']['selection_mesh_sig'] = model['binding']['selection_mesh_sig']
            write_json(trusted_path, trusted)
        else:
            key = 'selection_mesh_sig' if name == 'definition_selection_binding' else 'native_mesh_sig'
            model['definition'][key] = '0'*64
        model['binding']['model_hash'] = signature('model', model['definition'])
        publication['binding'] = model['binding'].copy()
        for path, group in ((audit, '/'), (field, '/VTKHDF')):
            with h5py.File(path, 'r+') as f:
                for key, value in model['binding'].items():
                    f[group].attrs[key] = value
    elif name in ('swapped_cells', 'repeated_vertex', 'vertex_order'):
        with h5py.File(field, 'r+') as f:
            conn = f['VTKHDF/Connectivity']
            first = conn[:8]
            if name == 'swapped_cells':
                conn[:8] = conn[8:16]
                conn[8:16] = first
            elif name == 'repeated_vertex':
                conn[1] = conn[0]
            else:
                conn[0], conn[1] = int(first[1]), int(first[0])
    elif name == 'missing_required': del model['binding']['native_version']
    elif name == 'duplicate_die': publication['dies'].append(copy.deepcopy(publication['dies'][0]))
    elif name == 'unknown_key': model['surprise'] = True
    elif name == 'wrong_type': model['binding']['native_version'] = 12
    elif name == 'unsupported_schema': model['schema'] = 'screen-model/999'
    elif name == 'invalid_enum': publication['dies'][0]['read_method'] = 'CV-CELL/1'
    elif name == 'wrong_side': publication['dies'][0]['material_side'] = 'wrong-side'
    elif name == 'unsafe_path': publication['files'][0]['path'] = '../audit.h5'
    elif name == 'symlink':
        audit.rename(root/'audit-target.h5'); audit.symlink_to('../audit-target.h5')
    elif name == 'hardlink':
        import os
        os.link(audit, root/'audit-alias.h5')
    elif name == 'trusted_result': publication['result_id'] = 'result-wrong'
    elif name == 'preview_digest': publication['binding']['preview_sha256'] = '0'*64
    elif name == 'missing_reference': del publication['summary']['temperature_kind']
    elif name == 'absolute_K_summary':
        publication['summary'].update(temperature_kind='absolute_K', peak_C=305.65)
    elif name == 'ambiguous_region': publication['dies'][1]['native_region_id'] = 7
    elif name == 'model_preimage': model['definition']['read_method'] = 'changed/1'
    elif name == 'native_preimage': model['native']['settings']['threads'] = 2
    elif name == 'selection_preimage': model['selection']['settings']['iteration_limit'] = 101
    elif name in ('missing_cv','duplicate_cv','missing_region'):
        with h5py.File(field, 'r+') as f:
            path = 'VTKHDF/CellData/' + ('native_region_id' if name == 'missing_region' else 'cv_id')
            f[path][0] = 999 if name != 'duplicate_cv' else f[path][1]
    elif name in ('invalid_dtype','invalid_endian','invalid_shape','external_dataset','virtual_dataset'):
        with h5py.File(audit, 'r+') as f:
            values = f['cv/T_cell_K'][:]; del f['cv/T_cell_K']
            if name == 'external_dataset':
                f.create_dataset('cv/T_cell_K', shape=values.shape, dtype='<f8', external=[('outside.bin', 0, h5py.h5f.UNLIMITED)])
            elif name == 'virtual_dataset':
                layout = h5py.VirtualLayout(shape=values.shape, dtype='<f8')
                layout[:] = h5py.VirtualSource('outside.h5', 'values', shape=values.shape)
                f.create_virtual_dataset('cv/T_cell_K', layout)
            else:
                f.create_dataset('cv/T_cell_K', data=values.reshape(2,12) if name == 'invalid_shape' else values,
                                 dtype='<f4' if name == 'invalid_dtype' else '>f8' if name == 'invalid_endian' else '<f8')
    elif name in ('different_axis','nonmonotone_axis','nan','inf','negative_volume','overflow'):
        with h5py.File(audit, 'r+') as f:
            if name == 'different_axis': f['struct/x_m'][1] = 9e-5
            elif name == 'nonmonotone_axis': f['struct/x_m'][1] = 0
            elif name == 'overflow':
                # Sparse extents exercise checked shape products without allocating huge axes.
                for axis in ('x', 'y'):
                    del f['struct/'+axis+'_m']
                    f.create_dataset('struct/'+axis+'_m', shape=(2**32+1,),
                                     chunks=(1024,), dtype='<f8', fillvalue=0)
            elif name == 'negative_volume': f['cv/volume_m3'][0] = -1
            else: f['cv/T_cell_K'][0] = math.nan if name == 'nan' else math.inf
    write_json(model_path, model)
    if name == 'duplicate_key':
        model_path.write_text(model_path.read_text().rstrip()[:-1]+',"native":{}}\n')
    # Refresh transport hashes for semantic corruptions so they test deeper validation.
    for item in publication['files']:
        path = root/item['name']
        item.update(bytes=path.stat().st_size, sha256=digest(path))
    if name == 'corrupt_attachment':
        with audit.open('ab') as f: f.write(b'corrupt')
    if name == 'truncated':
        with audit.open('r+b') as f: f.truncate(64)
    write_json(root/'publication.json', publication)
