"""Run every acceptance harness and propagate any failure."""
from pathlib import Path
import subprocess
import sys

here = Path(__file__).resolve().parent
commands = [[sys.executable, str(here / 'test_malformed.py')], [sys.argv[1]], [sys.executable, str(here / 'test_timeout.py')],
            [sys.executable, str(here / 'aggregate.py'), *sys.argv[2:]]]
failed = False
for command in commands:
    result = subprocess.run(command, timeout=100)
    failed = failed or result.returncode != 0
sys.exit(int(failed))
