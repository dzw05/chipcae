"""Byte equality and snapshot lifetime, with one Kokkos session per child."""
from pathlib import Path
import subprocess
import sys
import tempfile

case = ("3 1 1  0 1 2 3  0 1  0 1 "
        "scalar 1  1 1 1  0 0 0  0 0 0 0 "
        "300 300 2  1 0 0 0 1 1 1 18 "
        "2 A 0 0 0 2 1 1 1  B 2 0 0 3 1 1 2\n").encode()
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    reference = None
    for mode in ("path", "disk-object", "memory", "overwrite", "delete", "limit"):
        source, output = root / "input", root / "field"
        source.write_bytes(case)
        result = subprocess.run([sys.argv[1], mode, str(source), str(output)],
                                capture_output=True, timeout=60)
        assert result.returncode == 0, (mode, result.stderr)
        if mode == "limit":
            continue
        actual = result.stdout, output.read_bytes()
        if reference is None:
            reference = actual
        assert actual == reference, mode
        if mode == "overwrite":
            assert source.read_bytes() == b"invalid replacement"
        if mode == "delete":
            assert not source.exists()
