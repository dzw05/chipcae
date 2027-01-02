"""HDF5 1.10 variant: every library's symbols resolve (ldd -r), and the full link graph holds
exactly one HDF5 (1.10 serial) and no VTK."""
import os, re, subprocess, sys

args = sys.argv[1:]
if args and args[0] == '--require-bind-now':
    args = args[1:]
    if os.environ.get('LD_BIND_NOW') != '1':
        sys.exit('LINKGRAPH requires LD_BIND_NOW=1 in the test environment')
exe = args[0]
run = subprocess.run(['ldd', '-r', exe], capture_output=True, text=True)
out = run.stdout + run.stderr
bad = [l.strip() for l in out.splitlines() if 'undefined symbol' in l or 'not found' in l]
if run.returncode != 0 or bad:
    print(out)
    sys.exit('LINKGRAPH unresolved (rc=%d): %s' % (run.returncode, bad))
libs = {}
for line in run.stdout.splitlines():
    m = re.match(r'\s*(\S+)\s*(?:=>\s*(\S+))?', line)
    if m:
        libs[m[1]] = m[2] or m[1]
hdf5 = {k: v for k, v in libs.items() if k.startswith('libhdf5')}
vtk = [k for k in libs if k.startswith('libvtk')]
print('LINKGRAPH hdf5=', hdf5, 'vtk=', vtk)
if vtk:
    sys.exit('VTK present in link graph')
if list(hdf5) != ['libhdf5_serial.so.103']:
    sys.exit('link graph must contain exactly libhdf5_serial.so.103, got %r' % sorted(hdf5))
print('LINKGRAPH OK (ldd -r: no undefined symbols)')
