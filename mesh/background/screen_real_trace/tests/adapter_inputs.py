"""Exercise the import boundary separately, then run the complete CLI aggregate."""

from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import run_aggregate
from run_aggregate import evidence, generate


def check_build(record, cache=None):
    info = dict(line.split("=", 1) for line in Path(record).read_text().splitlines())
    assert sha256(Path(info["header"]).read_bytes()).hexdigest() == info["sha256"]
    library = Path(info["library"])
    print("mapper header", info["sha256"], "library", library,
          "SHA256", sha256(library.read_bytes()).hexdigest())
    if cache:
        # Standalone offline builds select dependency packages from the cache.
        entries = Path(cache).read_text().splitlines()
        missing = [name for name in ("CHIPCAE_ENABLE_ECAD", "CHIPCAE_ENABLE_JSONCONS")
                   if f"{name}:BOOL=ON" not in entries]
        assert not missing, f"missing dependency switches in CMake cache: {missing}"


def check_inputs(executable):
    if not __debug__:
        raise RuntimeError("Python assertions must be enabled")
    missing = ("authorization", "originals", "connections")
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as tmp:
        root = Path(tmp)
        for name in ("ring", "odb", "via", "span", "gap", "order", "million", *missing):
            board = root / name
            data = generate.board(board, "ring" if name in missing else name)
            if name in missing:
                del data[name]
            (board / "manifest.json").write_text(json.dumps(data), encoding="utf-8")
        subprocess.run([executable, root], check=True)
        for field in missing:
            result = root / field / "result"
            report = result / "evidence.json"
            assert (result / "evidence.sha256").read_text().strip() == sha256(report.read_bytes()).hexdigest()
            evidence.isolation(evidence.read_json(report))
            evidence.require_missing(evidence.read_json(report), field)


if __name__ == "__main__":
    # The component test can never substitute for the CLI or skip its branches.
    status = run_aggregate.main(Path(sys.argv[1]).resolve())
    check_inputs(Path(sys.argv[2]).resolve())
    check_build(*sys.argv[3:])
    sys.exit(status)
