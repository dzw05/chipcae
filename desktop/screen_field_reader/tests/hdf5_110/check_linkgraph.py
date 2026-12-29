"""HDF5 1.10 variant: the executable's full link graph holds exactly one HDF5 (1.10 serial) and no VTK."""
import re, subprocess, sys

exe = sys.argv[1]
out = subprocess.run(['ldd', exe], capture_output=True, text=True, check=True).stdout
libs = {}
for line in out.splitlines():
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
if 'not found' in hdf5['libhdf5_serial.so.103']:
    sys.exit('HDF5 1.10 library not resolvable')
print('LINKGRAPH OK')
