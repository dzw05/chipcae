"""Catch missing bodies, incorrect SI conversion, and bounding-box volume shortcuts."""
import json
import math
import pathlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as directory:
    root = pathlib.Path(directory)
    subprocess.run([sys.argv[2], directory, "normal"], check=True, capture_output=True)
    output = root / "boxes.json"
    result = subprocess.run([sys.argv[1], str(root / "bulk.step"), "-o", str(output),
                             "--step-scales", "1,0.001,0.001,0"], capture_output=True, text=True)
    assert result.returncode == 0, (result.returncode, result.stderr)
    data = json.loads(output.read_text())
    assert data["units"] == "m"
    assert data["bbox_tolerance_expansion"] is False
    bodies = {body["name"]: body for body in data["bodies"]}
    assert set(bodies) == {"lid", "unmapped"}, bodies
    for name, expected in [("lid", [.001,.001,0,.002,.002,.0005]),
                           ("unmapped", [.004,.001,0,.005,.002,.0005])]:
        body = bodies[name]
        assert all(math.isclose(a, b, rel_tol=1e-10, abs_tol=1e-12)
                   for a, b in zip(body["bbox_m"], expected)), body
        assert math.isclose(body["volume_m3"], 5e-10, rel_tol=1e-10), body
    rejected = subprocess.run([sys.argv[1], str(root / "bulk.step"), "-o", str(output),
                               "--step-scales", "nan,0.001,0.001,0"], capture_output=True)
    assert rejected.returncode == 2
