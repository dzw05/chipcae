import hashlib
import json
import pathlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as tmp:
    root = pathlib.Path(tmp)
    j = dict(axis_order=['x','y','z'], coordinate_unit='m',
             cv_id_formula='(i*ny+j)*nz+k', axes=dict(x=[0,1,3],y=[0,2],z=[0,4]))
    j.update(cv_id=[[[0]],[[1]]],temperature_K=[[[300]],[[310]]],material_ids=[[[2]],[[3]]])
    thermal = root/'thermal.json'
    csv = root/'temperature.csv'
    thermal.write_text(json.dumps(j))
    csv.write_text('# axes=x,y,z; order=C; cv_id=(i*ny+j)*nz+k; coordinates=m; temperature=K\ncv_id,i,j,k,x_m,y_m,z_m,temperature_K\n0,0,0,0,0.5,1,2,300\n1,1,0,0,2,1,2,310\n# outward_side_W=0\n')
    sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    def run(name, extra=(), expected=0, digest=None):
        out=root/name
        cmd=[sys.argv[1],str(thermal),str(csv),digest or sha(thermal),sha(csv),str(out)] + list(extra)
        p=subprocess.run(cmd,capture_output=True,text=True)
        assert (p.returncode == 0) == (expected == 0), (cmd,p.stdout,p.stderr)
        if expected:
            assert not out.exists(), p.stderr
            return
        return json.loads(p.stdout)
    a=run('a'); b=run('b')
    assert a['target_sha256']==b['target_sha256'] and a['binding_sha256']==b['binding_sha256']
    assert a['target_points']==16 and a['covered_points']==16 and a['min_T_K']==300 and a['max_T_K']==310
    assert (root/'a'/'mesh.hex8').read_bytes()==(root/'b'/'mesh.hex8').read_bytes()
    assert (root/'a'/'bindings.csv').read_bytes()==(root/'b'/'bindings.csv').read_bytes()
    run('wrong',expected=1,digest='0'*64)
    run('drop',['--drop-binding'],expected=1)
    j['axes']['x']=[0.5,2]
    thermal.write_text(json.dumps(j))
    run('centers',expected=1)
print('rb1 binding: deterministic generation and three negative cases passed')
