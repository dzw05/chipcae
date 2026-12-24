#!/usr/bin/env python3
"""One CTest, fixed manifest, independent oracles, no optional branches or skip status.

The request
operations below describe test adapters, not a new public protocol. They must be
wired to real leaf APIs in the implementation pass; no expected values are sent
to that seam. A rejection counts only after its diagnostic and disk state match.
"""
import argparse
import copy
import hashlib
import importlib.util
import json
import math
import os
from pathlib import Path
import resource
import struct
import subprocess
import sys
import tempfile
import time
import traceback

CASES = []


def case(name):
    def register(fn):
        CASES.append((name, fn))
        return fn
    return register


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def snapshot(root):
    return {str(p.relative_to(root)): ('link', os.readlink(p)) if p.is_symlink()
            else ('file', sha(p.read_bytes())) for p in root.rglob('*')
            if p.is_file() or p.is_symlink()}


class Suite:
    def __init__(self, args):
        self.driver = str(Path(args.driver).resolve())
        self.fixtures = Path(args.fixtures)
        # CTest reuses the build tree. Keep each run's exclusive installs and evidence separate.
        output_root = Path(args.output)
        output_root.mkdir(parents=True, exist_ok=True)
        self.output = Path(tempfile.mkdtemp(prefix='run-', dir=output_root))
        print(f'OUTPUT {self.output}', flush=True)
        self.expected = json.loads((self.fixtures/'expected.json').read_text())
        self.vectors = json.loads((self.fixtures/'hash-vectors.json').read_text())
        self.raw = (self.fixtures/'case-v3.json').read_bytes()
        self.input = json.loads(self.raw)
        spec = importlib.util.spec_from_file_location('synthetic', self.fixtures/'generate.py')
        self.gen = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.gen)
        self.vectors['origin'] = self.gen.originals(self.vectors, self.raw.decode(), self.expected['command-A'])
        self.geometry = self.gen.structured(self.input)

    def call(self, operation, **kwargs):
        if operation == 'write_receipt':
            kwargs.setdefault('context', self.vectors)
        result = subprocess.run([self.driver], input=json.dumps(dict(operation=operation, **kwargs)),
                                text=True, capture_output=True, timeout=180, check=False)
        require(result.returncode == 0,
                f'driver exit={result.returncode}: {result.stderr}; operation={operation}')
        return json.loads(result.stdout)

    def ok(self, operation, **kwargs):
        result = self.call(operation, **kwargs)
        require(result.get('ok') is True,
                f'{operation}: expected implemented success, received {result!r}')
        return result

    def rejected(self, operation, code, obj, field, root=None, **kwargs):
        before = snapshot(root) if root else None
        result = self.call(operation, **kwargs)
        if root:
            require(snapshot(root) == before, f'{operation}: changed installed/published state')
        require(result.get('ok') is False, f'{operation}: expected rejection, received {result!r}')
        errors = result.get('errors', [])
        require(any(e.get('code') == code and e.get('affected_object', {}).get('id') == obj
                    and e.get('field') == field and isinstance(e.get('reason'), str)
                    and e['reason'].strip() for e in errors),
                f'expected code={code}, object={obj}, field={field}, nonempty reason: {errors!r}')
        require(result.get('publication_blocked') is True, 'rejection did not block publication')
        return result

    def package(self, name):
        root = self.output/name
        root.mkdir(exist_ok=True)
        self.ok('write_receipt', path=str(root), case=self.input,
                geometry=self.geometry, model=self.gen.model_payload(self.vectors),
                context=self.vectors, evidence_mode='synthetic-functional-only', exact_precision_bits=64)
        receipt=json.loads((root/'receipt.json').read_text())
        require([f['name'] for f in receipt['files']] == self.gen.ATTACHMENTS,
                'writer did not install exactly the three sorted attachments')
        for entry in receipt['files']:
            require(entry['name']==entry['path'], 'attachment name differs from path')
            raw=(root/entry['path']).read_bytes()
            require(entry['bytes']==len(raw) and entry['sha256']==sha(raw),
                    'writer attachment bytes or raw hash wrong')
        self.ok('read_receipt', path=str(root), expected_case=self.input,
                expected_context=self.vectors)
        (root/'published-index.json').write_text('{"result_id":"R0"}\n')
        return root, receipt


@case('fixed-source-bytes')
def source(s):
    require(sha(s.raw) == s.expected['source'], 'fixture is not the frozen synthetic byte vector')
    got=s.ok('hash',kind='source',raw_hex=s.raw.hex())
    require(got['sha256'] == s.expected['source'], 'source byte hash mismatch')


for kind in ('input','physics','selection-mesh','preview-A','preview-B','command-A','command-B'):
    @case('fixed-hash-'+kind)
    def vector(s,kind=kind):
        preview=copy.deepcopy(s.vectors['preview_snapshot'])
        command=copy.deepcopy(s.vectors['submit_without_case'])
        if kind.endswith('B'):
            preview['selection']['settings']['pc']='GMG-z-B'
            command['preview_sha256']=s.expected['preview-B']
        payload = (s.input if kind in ('input','physics') else preview['selection']
                   if kind=='selection-mesh' else preview if kind.startswith('preview') else command)
        got=s.ok('hash',kind=kind.split('-')[0] if kind!='selection-mesh' else kind,payload=payload)
        require(got['sha256'] == s.expected[kind], f'{kind}: fixed digest mismatch')


# Prewritten canonical preimages are independent of codec output and deliberately
# use integer/simple string payloads so Python's numeric formatting is irrelevant.
HASH_PREIMAGES = {
    'native-mesh': '["native-mesh","screen-c14n/1",{"arrays":[],"method":"cc_struct_tpfa/1","method_version":"1","regions":[],"settings":{}}]',
    'operator': '["operator","screen-c14n/1",{"arrays":[],"method":"cc_struct_tpfa/1","order":"j,i,k"}]',
    'model': '["model","screen-c14n/1",{"method":"cc_struct_tpfa/1","operator_sig":"'+'a'*64+'"}]',
    'result': '["result","screen-c14n/1",{"cost":{"native_calls":1},"files":[{"bytes":3,"name":"artifacts/model.json","path":"artifacts/model.json","sha256":"'+'b'*64+'"}],"schema":"screen/1"}]'
}
for kind,preimage in HASH_PREIMAGES.items():
    @case('independent-projection-'+kind)
    def projection(s,kind=kind,preimage=preimage):
        payload=json.loads(preimage)[2]
        if kind=='result': payload['result_hash']='c'*64
        got=s.ok('hash',kind=kind,payload=payload)
        require(got['sha256']==sha(preimage.encode()), 'typed projection/files multiplicity wrong')


@case('field-logical-f8-hash-chunk-independent')
def field_hash(s):
    values=[c['T_cell_K'] for c in s.geometry['cells']]
    expected=sha(s.gen.f8_bytes(values))
    for chunk in (1,7,24):
        got=s.ok('field_hash',chunks=[values[i:i+chunk] for i in range(0,len(values),chunk)])
        require(got['sha256']==expected, 'logical row-order field hash depends on chunks')


@case('formatting-only-input')
def formatting(s):
    reformatted=json.dumps(s.input,ensure_ascii=False,separators=(',',':')).encode()
    require(sha(reformatted) != sha(s.raw), 'format mutation did not change bytes')
    a=s.ok('hash',kind='input',raw_hex=s.raw.hex())
    b=s.ok('hash',kind='input',raw_hex=reformatted.hex())
    require(a['sha256'] == b['sha256'] == s.expected['input'], 'canonical input changed')


JCS = [('{"z":1,"a":2}', '{"a":2,"z":1}'),
       ('{"😀":1,"\ue000":2}', '{"😀":1,"\ue000":2}'),
       ('[1e-7,1e-6,1e20,1e21,333333333.33333329]',
        '[1e-7,0.000001,100000000000000000000,1e+21,333333333.3333333]'),
       ('["\\b\\t\\n\\f\\r\\\"\\\\",4.50,2e-3]', '["\\b\\t\\n\\f\\r\\\"\\\\",4.5,0.002]')]
for i,(raw,expected) in enumerate(JCS):
    @case(f'jcs-{i}')
    def canonical(s,raw=raw,expected=expected):
        got=s.ok('canonical',raw_hex=raw.encode().hex())
        require(got['utf8_hex'] == expected.encode().hex(), 'RFC 8785 bytes differ')


INVALID_JSON = [b'{"x":1,"x":2}', b'{"a":{"x":1,"x":2}}', b'\xef\xbb\xbf{}',
                b'{"x":"\xff"}', b'{"x":NaN}', b'{"x":Infinity}', b'{"x":1e999}',
                b'{"x":9007199254740992}', b'{"x":"\\ud800"}', b'{}{}', b'', b'{']
for i,raw in enumerate(INVALID_JSON):
    @case(f'strict-json-{i}')
    def strict(s,raw=raw):
        result=s.call('parse_json',raw_hex=raw.hex())
        require(result.get('ok') is False and result.get('errors'),
                f'invalid JSON accepted or codec absent: {result!r}')
        for error in result['errors']:
            require(error.get('code') in ('INPUT_INVALID','INTEGRITY_FAILED'), 'wrong parser code')
            require(error.get('field') and error.get('reason') and error.get('affected_object'),
                    'parser diagnostic omitted object, field or reason')


@case('binary64-roundtrip')
def binary64(s):
    # Includes subnormals, normal boundary, adjacent doubles and the largest finite value.
    bits=[0,1,0x000fffffffffffff,0x0010000000000000,0x3ff0000000000000,
          0x3ff0000000000001,0x7fefffffffffffff,0x8000000000000001,0xffefffffffffffff]
    got=s.ok('f8_roundtrip',bits=[f'{v:016x}' for v in bits])
    require(got['bits'] == [f'{v:016x}' for v in bits], 'f8 bit pattern changed')


@case('receipt-model-all-fields-roundtrip')
def roundtrip(s):
    model=s.gen.model_payload(s.vectors)
    got=s.ok('model_roundtrip',model=model)
    require(got['model'] == model, 'model fields, required nulls or reasons changed')
    require(got['eligible'] is False, 'synthetic result acquired engineering eligibility')


@case('receipt-package-all-fields-roundtrip')
def receipt_roundtrip(s):
    root,original=s.package('roundtrip-complete')
    got=s.ok('read_receipt',path=str(root),expected_case=s.input,expected_context=s.vectors)
    require(got['receipt']==original, 'receipt bindings, loads, checks, cost or files changed')
    # JSON equality alone ignores integer/float and signed-zero distinctions.
    def bits(value):
        if isinstance(value,float): return ('f8',struct.pack('<d',value).hex())
        if isinstance(value,list): return [bits(x) for x in value]
        if isinstance(value,dict): return {k:bits(v) for k,v in value.items()}
        return (type(value).__name__,value)
    require(bits(got['receipt'])==bits(original), 'receipt numeric types or f8 bits changed')


@case('stricter-applicable-gate')
def stricter_gate(s):
    value=math.nextafter(2e-10,math.inf)
    got=s.ok('numerical_gate',gate='residual_relative',value_hex=value.hex(),
             mandatory_evidence=True,applicable_limits_hex=[(3e-10).hex(),(2e-10).hex()])
    require(got['status']=='FAIL', 'less strict common threshold overrode applicable gate')


@case('independent-power-and-moments')
def power(s):
    rows=s.geometry['source_rows']
    totals={key:math.fsum(r['power_W'] for r in rows if (r['die_id'],r['spot_id'])==key)
            for key in [('D1',None),('D1','S1'),('D2',None)]}
    for key,expected in [(('D1',None),.05),(('D1','S1'),.03),(('D2',None),0.)]:
        require(abs(totals[key]-expected) <= 1e-10 + 5.5e-6*abs(expected), 'independent power enumeration failed')
    geometric=[math.fsum(r['geometry_moment_Wm'][d] for r in rows) for d in range(3)]
    discrete=[math.fsum(r['power_W']*s.geometry['cells'][r['cv_id']]['xyz_m'][d]
                        for r in rows) for d in range(3)]
    for a,b in zip(geometric,s.expected['geometry_moment_Wm']):
        require(abs(a-b)<=1e-20, 'independent geometric moment failed')
    require(abs(discrete[0]-geometric[0])>1e-9, 'fixture lost off-center moment distinction')
    got=s.ok('inspect_sources',case=s.input,cells=s.geometry['cells'],rows=rows)
    require(got['source_power_W'] == [totals[('D1',None)],totals[('D1','S1')],totals[('D2',None)]],
            'background, spot, zero neighbor not preserved')
    require(got['geometry_moment_Wm'] == geometric and got['load_moment_Wm'] == discrete,
            'geometric and discrete moments conflated')
    require(got['package_W'] == math.fsum(totals.values()), 'package power changed')


for variant in ('no-spots','full-coverage','partial-intersection','tied-peaks','zero-neighbor'):
    @case('die-search-'+variant)
    def search(s,variant=variant):
        value=copy.deepcopy(s.input)
        if variant=='no-spots': value['dies'][0]['spots']=[]
        if variant=='full-coverage': value['dies'][0]['spots'][0]['rect_um']=[0,0,160,160]
        if variant=='partial-intersection': value['dies'][0]['spots'][0]['rect_um']=[61,33,101,73]
        grid=s.gen.structured(value)
        got=s.ok('search_dies',case=value,cells=grid['cells'],source_rows=grid['source_rows'])
        require([d['die_id'] for d in got['dies']] == ['D1','D2'], 'lost zero-power neighbor')
        for die in got['dies']:
            cells=[c for c in grid['cells'] if c['die_id']==die['die_id']]
            require(len(die['candidates']) == len(cells), 'candidate lost, including ties')
            require(sorted(p['cv_id'] for p in die['candidates']) == [c['cv_id'] for c in cells],
                    'candidate support not bijective')
            keys=[(-p['temperature_C'],p['die_id'].encode(),*p['xyz_um'],
                   p['material_side'].encode(),p['cv_id'],tuple(p['parts']))
                  for p in die['candidates']]
            require(keys==sorted(keys), 'candidate tie order differs from contract')
            weighted=math.fsum(c['T_cell_K']*c['volume_m3'] for c in cells)/math.fsum(c['volume_m3'] for c in cells)-273.15
            require(abs(die['mean_C']-weighted)<=1e-12, 'mean not volume weighted')
            if die['die_id']=='D1' and variant=='full-coverage':
                require(die['outside_spot']['peak'] is None and die['outside_spot']['reason'],
                        'full coverage requires null plus reason')
            else:
                require(die['outside_spot']['peak'] is not None, 'outside search omitted')
                peak=die['outside_spot']['peak']
                owner=next(c for c in cells if c['cv_id']==peak['cv_id'])
                require(all(a*1e6 <= x <= b*1e6 for x,(a,b) in
                            zip(peak['xyz_um'],owner['bounds_m'])), 'outside peak escaped support')
                source_die=next(d for d in value['dies'] if d['die_id']==die['die_id'])
                for spot in source_die['spots']:
                    r=spot['rect_um']; x,y,_=peak['xyz_um']
                    require(not (r[0] < x < r[2] and r[1] < y < r[3]),
                            'outside peak lies in active spot')


@case('probe-complete-key-origin-merge')
def probes(s):
    key=dict(source_result_id='R0',die_id='D1',frame='design',xyz_um=[40,40,60],
             material_side='D1',read_method='cv-cell/1')
    other=dict(key,material_side='D2')
    got=s.ok('probe_merge',probes=[dict(key=key,origins=['previous','fixed']),
                                 dict(key=key,origins=['fixed']),dict(key=other,origins=['fixed'])],
             cells=s.geometry['cells'])
    require(len(got['probes'])==2, 'merged unequal complete keys')
    same=next(p for p in got['probes'] if p['key']==key)
    require(same['origins']==['fixed','previous'], 'origins not unique and sorted')
    absent=next(p for p in got['probes'] if p['key']==other)
    require(absent['point'] is None, 'cross-side probe substituted')
    require(any(m['code']=='POINT_MISSING' and m['reason'] for m in absent['missing']),
            'missing same-side point lacks reason')


for branch in ('correct','missing-subtraction','double-subtraction','direct-read','missing-reference'):
    @case('V03-'+branch)
    def temperature(s,branch=branch):
        native=35.63768216846236
        kind='summary' if branch=='direct-read' else 'relative_stress_free'
        shown=60.63768216846236 if branch in ('correct','direct-read','missing-reference') else (
            70.63768216846236 if branch=='missing-subtraction' else 50.63768216846236)
        args=dict(kind=kind,native_value=shown if kind=='summary' else native,
                  ambient_C=35.,stress_free_C=None if branch=='missing-reference' else 25.,
                  reported_C=shown)
        if branch=='missing-reference':
            s.rejected('temperature','REFERENCE_MISSING','M01','/model/temperature_kind',**args)
        elif branch in ('missing-subtraction','double-subtraction'):
            s.rejected('temperature','VERIFICATION_FAILED','D1','/dies/0/peak_C',**args)
        else:
            got=s.ok('temperature',**args)
            require(abs(got['temperature_C']-60.63768216846236)<=1e-12, 'V03 conversion wrong')


for gate,threshold,inclusive in [('residual_relative',3e-10,True),('max_cell_abs_W',1e-8,False),
                                ('global_W',1e-9,False)]+[(side,1e-9,False) for side in ('xmin','xmax','ymin','ymax')]:
    for position in ('below','equal','above'):
        for sign in (-1,1):
            if gate=='residual_relative' and sign<0: continue
            @case(f'gate-{gate}-{position}-{sign}')
            def boundary(s,gate=gate,threshold=threshold,inclusive=inclusive,position=position,sign=sign):
                value={'below':math.nextafter(threshold,0.),'equal':threshold,
                       'above':math.nextafter(threshold,math.inf)}[position]*sign
                expected='PASS' if position=='below' or position=='equal' and inclusive else 'FAIL'
                got=s.ok('numerical_gate',gate=gate,value_hex=value.hex(),mandatory_evidence=True)
                require(got['status']==expected, f'{gate}: original-precision boundary wrong')
                require(got['eligible'] is False, 'functional boundary enabled engineering acceptance')


@case('adiabatic-opposite-sign-cancellation')
def cancellation(s):
    got=s.ok('numerical_checks',side_W=dict(xmin=2e-9,xmax=-2e-9,ymin=0.,ymax=0.,zmin=-.08,zmax=.08))
    require(got['side_status']['xmin']=='FAIL' and got['side_status']['xmax']=='FAIL',
            'opposite side failures cancelled')


for evidence in ('missing','UNVERIFIED','CONFLICT'):
    @case('mandatory-evidence-'+evidence)
    def mandatory(s,evidence=evidence):
        got=s.call('numerical_checks',mandatory_evidence=evidence,residual_relative=0.)
        require(got.get('accepted') is False and got.get('status') in ('UNVERIFIED','CONFLICT'),
                'missing/unresolved/conflicting evidence accepted')
        require(got.get('provenance') and got.get('publication_blockers'), 'lost unresolved provenance')


for mutation in json.loads((Path(__file__).parent.parent/'fixtures/mutations.json').read_text()):
    @case('package-'+mutation['id'])
    def mutate(s,mutation=mutation):
        root,receipt=s.package(mutation['id'])
        segments=mutation['pointer'].strip('/').split('/')
        parent=receipt
        for segment in segments[:-1]: parent=parent[int(segment)] if isinstance(parent,list) else parent[segment]
        key=int(segments[-1]) if isinstance(parent,list) else segments[-1]
        if mutation['operation']=='remove': del parent[key]
        elif mutation['operation']=='duplicate': parent.append(copy.deepcopy(parent[key]))
        else: parent[key]=mutation['value']
        (root/'receipt.json').write_text(json.dumps(receipt)+'\n')
        s.rejected('read_receipt',mutation['code'],mutation['object'],mutation['field'],root=root,
                   path=str(root),expected_case=s.input,expected_context=s.vectors)


for fault in ('symlink','hardlink','truncation','changed-byte'):
    @case('controlled-file-'+fault)
    def files(s,fault=fault):
        root,_=s.package(fault)
        path=root/'artifacts/audit.h5'
        if fault in ('symlink','hardlink'):
            original=root/'original.h5'
            path.rename(original)
            if fault=='symlink': path.symlink_to('../original.h5')
            else: os.link(original,path)
        elif fault=='truncation': path.write_bytes(path.read_bytes()[:16])
        else:
            data=bytearray(path.read_bytes()); data[-1]^=1; path.write_bytes(data)
        s.rejected('read_receipt','INTEGRITY_FAILED','artifacts/audit.h5','/files/0',root=root,
                   path=str(root),expected_case=s.input,expected_context=s.vectors)


for fault in ('exclusive-create','write','flush','close','file-sync','install-no-replace','directory-sync'):
    @case('writer-fault-'+fault)
    def persistence(s,fault=fault):
        root=s.output/('writer-'+fault); root.mkdir(exist_ok=True)
        (root/'published-index.json').write_text('{"result_id":"R0"}\n')
        s.rejected('write_receipt','PERSISTENCE_FAILED','A1','/binding/attempt_id',root=root,
                   path=str(root),case=s.input,fail_at=fault)
        require(not (root/'receipt.json').exists(), 'receipt installed before durable attachments')


@case('duplicate-delivery-preserves-first')
def delivery(s):
    root,_=s.package('first-delivery')
    before=snapshot(root)
    result=s.call('write_receipt',path=str(root),case=s.input)
    require(snapshot(root)==before,'duplicate delivery changed first package')
    require(result.get('ok') is False and result.get('errors'), 'duplicate delivery not rejected')


for method in ('cc_struct_tpfa/1','fvm_hmm_face/1'):
    @case('method-lock-missing-'+method)
    def lock(s,method=method):
        s.rejected('verify_method','UNSUPPORTED','A1','/binding/method',method=method,
                   capability_version='synthetic-only',external_locks=[])


# Every descriptor is a concrete synthetic mutation. The implementation must validate
# these before allocation or operator replay. No schema inventory is inferred from output.
AUDIT_FAULTS = ['big-endian','wrong-rank','wrong-shape','scalar-instead-of-one',
                'size-overflow','bad-offset','out-of-range-reference','nonpositive-volume',
                'soft-link','external-link','object-alias','virtual-dataset','external-storage',
                'missing-exact-mirror','part-not-bijection','region-owner','source-intersection',
                'spot-union','mirrored-internal-power','boundary-side','changed-axis',
                'changed-conductance','changed-material-evidence','block-die-overlap',
                'block-source-not-original-id','cv-dof-not-inverse','wrong-z-contiguous-order',
                'substituted-CSR','missing-order','bad-MG-reference']
for fault in AUDIT_FAULTS:
    @case('audit-'+fault)
    def audit(s,fault=fault):
        if fault=='size-overflow':
            s.rejected('validate_block_header','INTEGRITY_FAILED','artifacts/audit.h5','/files/0',
                       dataset='/struct/x_m',dtype='f8',shape=[4294967296,4294967296])
            return
        root,receipt=s.package('audit-'+fault)
        edits={
            'big-endian':('/cv/volume_m3','big-endian'),
            'wrong-rank':('/cv/centroid_m','flatten'),
            'wrong-shape':('/cv/centroid_m','shorten'),
            'scalar-instead-of-one':('/eq/reference_K','scalar'),
            'size-overflow':('/struct/x_m','huge'),
            'bad-offset':('/cv/part_off','negative'),
            'out-of-range-reference':('/cv/part','out-of-range'),
            'nonpositive-volume':('/cv/volume_m3','negative'),
            'soft-link':('/cv/volume_m3','soft-link'),
            'external-link':('/cv/volume_m3','external-link'),
            'object-alias':('/cv/volume_m3','hard-link'),
            'virtual-dataset':('/cv/volume_m3','virtual'),
            'external-storage':('/cv/volume_m3','external-storage'),
            'missing-exact-mirror':('/exact','delete'),
            'part-not-bijection':('/cv/part','duplicate'),
            'region-owner':('/cv/native_region_id','out-of-range'),
            'source-intersection':('/source/volume_m3','increment'),
            'spot-union':('/source/outside_m3','increment'),
            'mirrored-internal-power':('/face/out_hi_W','zero'),
            'boundary-side':('/struct/boundary_side','increment'),
            'changed-axis':('/struct/x_m','increment'),
            'changed-conductance':('/struct/gx_W_K','increment'),
            'changed-material-evidence':(None,'material-evidence'),
            'block-die-overlap':('/struct/block_bounds','duplicate'),
            'block-source-not-original-id':('/struct/block_source_id','out-of-range'),
            'cv-dof-not-inverse':('/struct/dof_cv','duplicate'),
            'wrong-z-contiguous-order':('/struct/cv_dof','reverse'),
            'substituted-CSR':('/eq/substituted_CSR','add'),
            'missing-order':('/struct/order','delete'),
            'bad-MG-reference':('/struct/mg_arrays','delete')}
        path,edit=edits[fault]
        if edit=='material-evidence':
            model_path=root/'artifacts/model.json'
            value=json.loads(model_path.read_text())
            value['definition']['material_evidence']={'source':'substituted'}
            model_path.write_text(json.dumps(value)+'\n')
        else:
            meta=s.call('fixture_edit_hdf5',path=str(root/'artifacts/audit.h5'),
                        dataset=path,edit=edit)
            require(meta.get('edited') is True, 'test HDF5 mutation failed')
        # Re-seal files and result to force semantic validation beyond outer hashes.
        for entry in receipt['files']:
            raw=(root/entry['path']).read_bytes()
            entry.update(bytes=len(raw),sha256=sha(raw))
        payload={k:v for k,v in receipt.items() if k!='result_hash'}
        receipt['result_hash']=s.ok('hash',kind='result',payload=payload)['sha256']
        (root/'receipt.json').write_text(json.dumps(receipt)+'\n')
        s.rejected('read_receipt','INTEGRITY_FAILED','artifacts/audit.h5','/files/0',root=root,
                   path=str(root),expected_case=s.input,expected_context=s.vectors)


@case('hmm-original-row-order-and-recovery')
def hmm(s):
    # Two local rows with nontrivial source/moment projection, one fixed face.
    original=dict(row_off=[0,2,4],col=[1,0,0,1],A_W_K=[-1.,3.,-1.,2.],
                  rhs_W=[1.,0.],x_K=[.4,.2],reference_K=[300.],
                  local_S=[2.,-1.,-1.,2.],local_face=[1,0],local_b=[1.,1.],
                  local_alpha=[2.],source_vector=[.08,1e-6,2e-6,3e-6],
                  local_L=[[.5,1.,0.,0.],[.5,0.,1.,0.]],
                  restore=[1.,0.,0.,0.],out_lo_W=.125,out_hi_W=-.124)
    result=s.ok('hmm_roundtrip',audit=original)
    for field in ('x_K', 'rhs_W'):
        s.rejected('hmm_nonfinite','INTEGRITY_FAILED','artifacts/audit.h5','/files/0',
                   audit=original,nonfinite_field=field)
    require(result['audit']==original, 'HMM native CSR or local order was rewritten')
    expected_load=[math.fsum(a*b for a,b in zip(row,original['source_vector']))
                   for row in original['local_L']]
    require(result['projected_load_W']==expected_load, 'HMM load/moment projection differs')
    require(struct.pack('<dd',result['out_lo_W'],result['out_hi_W']) ==
            struct.pack('<dd',.125,-.124),
            'independent noncancelling face evidence was forced antisymmetric')


for material in ('M1','M2','M3'):
    @case('material-association-'+material)
    def material_case(s,material=material):
        got=s.ok('material_association',case=s.input,material_id=material,
                 geometry=s.geometry,model=s.gen.model_payload(s.vectors))
        expected=[c['cv_id'] for c in s.geometry['cells'] if
                  ('M3' if c['die_id'] else 'M1' if c['xyz_m'][2]<40e-6 else 'M2')==material]
        require(got['cv_ids']==expected, 'material association lost or crossed region')


for chunk,run in ((257,509),(4096,8191)):
    @case(f'million-records-{chunk}-{run}')
    def scale(s,chunk=chunk,run=run):
        root=s.output/f'scale-{chunk}-{run}'; root.mkdir(exist_ok=True)
        start=time.monotonic()
        source=root/'source.jsonl'
        with source.open('w') as stream:
            for i in range(1_000_000): stream.write(json.dumps(s.gen.record(i),separators=(',',':'))+'\n')
        target=root/'read.jsonl'
        got=s.ok('stream_roundtrip',source=str(source),destination=str(target),
                 cells=1_000_000,chunk_records=chunk,merge_run_records=run)
        require(target.is_file(), 'no streamed output')
        count=0
        # Oracle sorts seven temperature buckets, then the complete object/coordinate key.
        # Generate one bucket at a time to avoid retaining a million Python objects.
        with target.open() as stream:
            for bucket in range(6,-1,-1):
                for die in ('D1','D2'):
                    for x in range(100):
                        for y in range(100):
                            for z in range(100):
                                i=z*10000+y*100+x
                                if i%7!=bucket or ('D1' if i%2==0 else 'D2')!=die: continue
                                row=json.loads(next(stream))
                                require(row==s.gen.record(i), f'merged record differs at {count}')
                                count+=1
            require(stream.readline()=='', 'extra merged record')
        require(count==1_000_000 and got['candidate_count']==count and got['probe_count']==count,
                'scale dropped candidates/probes')
        require(got['whole_process_peak_rss_bytes']<=1_000_000_000, 'leaf RSS limit exceeded')
        require(got['exchange_bytes']>=target.stat().st_size, 'exchange byte accounting missing')
        require(got['end_rss_bytes']>0 and got['failure_cost_s']>=0., 'cost evidence missing')
        print(json.dumps(dict(case='scale',wall_s=time.monotonic()-start,**got)),flush=True)


@case('writer-missing-origin')
def missing_origin(s):
    root = s.output/'missing-origin'
    root.mkdir()
    context = copy.deepcopy(s.vectors)
    del context['origin']
    s.rejected('write_receipt', 'INPUT_INVALID', '', '/binding/origin', root=root,
               path=str(root), case=s.input, context=context, geometry=s.geometry,
               model=s.gen.model_payload(s.vectors))
    require(not (root/'receipt.json').exists(), 'writer installed without originals')


@case('reader-missing-origin')
def reader_missing_origin(s):
    root, _ = s.package('reader-missing-origin')
    context = copy.deepcopy(s.vectors)
    del context['origin']
    s.rejected('read_receipt', 'INPUT_INVALID', '', '/binding/origin', root=root,
               path=str(root), expected_case=s.input, expected_context=context)


@case('reader-conflicting-original-case')
def conflicting_original(s):
    root, _ = s.package('conflicting-case')
    context = copy.deepcopy(s.vectors)
    changed = copy.deepcopy(s.input)
    changed['dies'][0]['power_W'] += 1
    context['origin']['case'] = json.dumps(changed)
    result = s.rejected('read_receipt', 'INTEGRITY_FAILED', 'artifacts/audit.h5', '/files/0',
                        root=root, path=str(root), expected_case=s.input, expected_context=context)
    require(result['errors'][0]['reason'] == 'authoritative case differs from input',
            'conflict did not reach direct case comparison')


@case('hmm-manufactured-package')
def hmm_package(s):
    subprocess.run([sys.executable, '-B', str(Path(__file__).with_name('hmm_package.py')),
                    s.driver, str(s.fixtures), str(s.output)], check=True, timeout=180)


@case('wide-versus-deep-json')
def nesting(s):
    wide = [[{}] for _ in range(300)]
    result = s.ok('parse_json', raw_hex=json.dumps(wide).encode().hex())
    require(result['value'] == wide, 'sibling arrays counted towards depth')
    s.rejected('parse_json', 'INPUT_INVALID', 'json', '/',
               raw_hex=(b'['*129 + b']'*129).hex())


@case('jcs-large-binary64')
def large_number(s):
    raw = b'[1.0000000000000001e18]'
    result = s.ok('canonical', raw_hex=raw.hex())
    require(bytes.fromhex(result['utf8_hex']) == b'[1000000000000000100]',
            'expected shortest round-trippable decimal significand')


@case('execute-originals')
def execute_originals(s):
    key = dict(source_result_id='R0', die_id='D1', frame='design', xyz_um=[40,40,60],
               material_side='D1', read_method='cv-cell/1')
    for label in ('merged', 'metric', 'key', 'extra'):
        root = s.output / ('execute-'+label)
        root.mkdir()
        context = copy.deepcopy(s.vectors)
        request = json.loads(context['origin']['request'])
        request['probes'] = [dict(key=key.copy(), origins=['prior'])]
        if label == 'metric':
            request['requirements']['metrics'] = ['ranking']
        elif label == 'key':
            request['probes'][0]['key']['xyz_um'][2] = '60'
        elif label == 'extra':
            request['unexpected'] = 42
        context['origin']['request'] = json.dumps(request)
        args = dict(path=str(root), case=s.input, context=context, geometry=s.geometry,
                    model=s.gen.model_payload(context))
        if label == 'merged':
            written = s.ok('write_receipt', **args)
            got = s.ok('read_receipt', path=str(root), expected_case=s.input,
                       expected_context=context)
            require(got['receipt']==written['receipt'], 'execute probes lost on read')
            probes = got['receipt']['probes']
            require(len(probes)==1 and probes[0]['key']==key and probes[0]['origins']==['prior']
                    and probes[0]['point'] is not None, 'execute probes not bound')
        else:
            s.rejected('write_receipt','INTEGRITY_FAILED','artifacts/audit.h5','/files/0',
                       root=root, **args)


@case('hdf5-rechunked-field')
def rechunk(s):
    root, receipt = s.package('chunks')
    path = root/'artifacts/field.vtkhdf'
    field = receipt['evidence']['field_sha256']
    expected = sha(s.gen.f8_bytes([v['T_cell_K'] for v in s.geometry['cells']]))
    require(field == expected, 'wrong field digest')
    s.call('fixture_edit_hdf5', path=str(path), dataset='/VTKHDF/CellData/T_cell_K',
           edit='rechunk')
    raw = path.read_bytes()
    receipt['files'][1].update(bytes=len(raw), sha256=sha(raw))
    receipt['result_hash'] = s.ok('hash', kind='result', payload=receipt)['sha256']
    (root/'receipt.json').write_text(json.dumps(receipt))
    got = s.ok('read_receipt', path=str(root), expected_case=s.input, expected_context=s.vectors)
    require(got['receipt']==receipt, 'logical rows changed after partial final HDF5 chunk')


@case('case-schema-and-material-evidence')
def case_schema(s):
    for field, edit in [('/extra', lambda v:v.update(extra=1)),
                        ('/material_evidence', lambda v:v['materials'][0].update(
                            tensor=dict(kind='scalar',values_W_mK=[v['materials'][0].pop('k_W_mK')]))),
                        ('/materials',lambda v:v['materials'][0].update(k_W_mK=True)),
                        ('/metrics',lambda v:v['metrics'].append('hotspot'))]:
        root = s.output / ('invalid-'+field[1:])
        root.mkdir()
        value = copy.deepcopy(s.input)
        edit(value)
        s.rejected('write_receipt','INPUT_INVALID','case',field,root=root,
                   path=str(root),case=value,context=s.vectors,geometry=s.geometry,
                   model=s.gen.model_payload(s.vectors))


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--driver',required=True)
    parser.add_argument('--fixtures',required=True)
    parser.add_argument('--output',required=True)
    args=parser.parse_args()
    names=[name for name,_ in CASES]
    require(len(names)==len(set(names)), 'duplicate manifest case')
    # Fixed checked-in list prevents accidental removal/disabled registration.
    manifest=json.loads((Path(args.fixtures)/'manifest.json').read_text())
    require(names==manifest,'discovered cases differ from mandatory manifest')
    suite=Suite(args)
    executed=passed=0
    failures=[]
    start=time.monotonic()
    for name,fn in CASES:
        executed+=1
        t=time.monotonic()
        try:
            fn(suite)
            passed+=1
            print(f'PASS {name}',flush=True)
        except Exception as error:
            failures.append(dict(name=name,error=str(error)))
            print(f'FAIL {name}: {error}',flush=True)
            traceback.print_exc()
        print(f'COST {name} wall_s={time.monotonic()-t:.6f}',flush=True)
    summary=dict(discovered=len(names),executed=executed,passed=passed,failed=len(failures),
                 skipped=0,failures=failures,wall_s=time.monotonic()-start,
                 harness_peak_rss_bytes=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss*
                 (1 if sys.platform=='darwin' else 1024))
    (suite.output/'summary.json').write_text(json.dumps(summary,indent=2)+'\n')
    print('COUNTS '+json.dumps({k:v for k,v in summary.items() if k!='failures'}),flush=True)
    return int(passed!=len(manifest) or executed!=len(manifest))


if __name__=='__main__':
    sys.exit(main())
