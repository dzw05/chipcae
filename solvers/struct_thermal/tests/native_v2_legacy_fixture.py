import hashlib
import math
import pathlib
import subprocess
import sys
import tempfile

exe, fixture, v2_fixture = sys.argv[1:]
v1 = pathlib.Path(fixture).read_bytes()
assert len(v1) == 111
assert hashlib.sha256(v1).hexdigest() == "b4d1cbc0fded0f471d89b45de61d6de202108b916871b1e69056c343d4108613"
v2 = pathlib.Path(v2_fixture).read_bytes()
with tempfile.TemporaryDirectory() as tmp:
    root = pathlib.Path(tmp)
    outputs = []
    for version, data in ((1, v1), (2, v2)):
        inp, out = root / f"v{version}.native", root / f"v{version}.field"
        inp.write_bytes(data)
        result = subprocess.run([exe, str(inp), str(out)], check=True, capture_output=True)
        outputs.append((result.stdout, out.read_bytes()))
    assert outputs[0] == outputs[1], "v1/v2 CSV or saved field bytes differ"
    rows = outputs[0][0].decode().splitlines()
    assert math.isclose(float(rows[1].split(",")[1]), 304.75, abs_tol=1e-10, rel_tol=1e-12)
    assert math.isclose(float(rows[2].split(",")[1]), 300.25, abs_tol=1e-10, rel_tol=1e-12)
