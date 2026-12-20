"""Exercise the import boundary separately, then run the complete CLI aggregate."""

from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import run_aggregate
from run_aggregate import evidence, generate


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
    sys.exit(status)
