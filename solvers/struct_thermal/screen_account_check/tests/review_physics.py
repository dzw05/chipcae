"""Additional analytic probes; existing fixture inputs and goldens stay unchanged."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile

exe, manifest = sys.argv[1:]
cases = json.loads(Path(manifest).read_text())

def probe(item):
    return copy.deepcopy(next(c['fixture'] for c in cases if c['item'] == item))

checks = []
f = probe('robin.series')
f['axes']['x'] = [0, 2]
f['axes']['y'] = [0, 4]
checks.append(('area_robin', f, 'robin.series', dict(B=16, face_T=302, outward=-32), 0))
for name, spots, expected, reject in [
    ('covered_peak', [[1, 2]], 300, 0),
    ('empty_spots', [], 304, 0),
    ('covered_all', [[0, 2]], None, 1),
    ('three_dimensional', [[1, 2, 0, 1, 0, 1]], 300, 0),
]:
    f = probe('readout.outside_spot_peak')
    f['spots'] = spots
    checks.append((name, f, 'readout.outside_spot_peak', expected, reject))
with tempfile.TemporaryDirectory() as directory:
    for name, f, item, expected, reject in checks:
        f.update(case_id=name, requested_item=item, reference_result=expected)
        path = Path(directory) / (name + '.json')
        path.write_text(json.dumps(f))
        result = subprocess.run([exe, str(path)], capture_output=True, text=True, check=False)
        row = json.loads(result.stdout)['implementation'][0]
        assert result.returncode == reject, (name, row)
        if not reject:
            assert row['actual'] == expected, (name, row)
        else:
            assert row['diagnostic'] == 'POINT_MISSING', (name, row)
        print('PASS', name)
