"""Counter-example for --allow-shlib-undefined: a library with a missing symbol must be rejected.

1. Without LD_BIND_NOW the probe runs (rc 0): lazy binding hides the missing symbol.
2. With LD_BIND_NOW=1 the loader must refuse to start it and name the undefined symbol.
3. check_linkgraph.py must reject the probe because ldd -r reports the undefined symbol.
"""
import os, subprocess, sys

checker, probe = sys.argv[1], sys.argv[2]
missing = 'h110_symbol_defined_nowhere'
lazy_env = {k: v for k, v in os.environ.items() if k != 'LD_BIND_NOW'}
lazy = subprocess.run([probe], env=lazy_env, capture_output=True, text=True)
print('lazy rc=%d' % lazy.returncode)
if lazy.returncode != 0:
    sys.exit('negative fixture broken: probe should run under lazy binding')
now = subprocess.run([probe], env=dict(lazy_env, LD_BIND_NOW='1'), capture_output=True, text=True)
print('bind-now rc=%d %s' % (now.returncode, now.stderr.strip()))
if now.returncode == 0 or missing not in now.stderr:
    sys.exit('LD_BIND_NOW=1 did not reject the missing symbol')
chk = subprocess.run([sys.executable, checker, probe], capture_output=True, text=True)
print('checker rc=%d %s' % (chk.returncode, (chk.stdout + chk.stderr).strip()))
if chk.returncode == 0 or missing not in chk.stdout + chk.stderr:
    sys.exit('check_linkgraph.py did not reject the missing symbol')
print('NEGATIVE OK: missing symbol rejected by LD_BIND_NOW=1 and ldd -r')
