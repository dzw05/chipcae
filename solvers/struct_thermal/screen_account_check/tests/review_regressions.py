"""Independent source-deposition checks for PR 567 review regressions."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile

exe, manifest = sys.argv[1:]
base = json.loads(Path(manifest).read_text())[0]['fixture']
with tempfile.TemporaryDirectory() as directory:
    for name, ids, powers, reject in [
        ('consistent', ['A', 'B'], [2, 6], False),
        ('wrong_deposition', ['A', 'B'], [6, 2], True),
        ('missing_id', ['A'], [2, 6], True),
    ]:
        fixture = copy.deepcopy(base)
        fixture.update(case_id=name, requested_item='source.total', reference_result=8,
                       mutation=dict(field='source_die_ids', value=ids))
        for cell, power in zip(fixture['cells'], powers):
            cell['Q'] = power
        path = Path(directory) / (name + '.json')
        path.write_text(json.dumps(fixture))
        result = subprocess.run([exe, str(path)], capture_output=True, text=True, check=False)
        row = json.loads(result.stdout)['implementation'][0]
        if result.returncode != int(reject) or (reject and row.get('diagnostic') != 'source.per_die'):
            raise RuntimeError(f'{name}: exit={result.returncode}, row={row}')
        print('PASS', name)
