"""Include CLI startup, writing and exit in the measured interval."""

import json
from pathlib import Path
import shutil
import subprocess
import time


def tree_kib(pid):
    pending, seen = [pid], set()
    rss = pss = 0
    while pending:
        current = pending.pop()
        if current in seen:
            continue
        seen.add(current)
        proc = Path("/proc") / str(current)
        try:
            for entry in (proc / "smaps_rollup").read_text().splitlines():
                if entry.startswith("Rss:"):
                    rss += int(entry.split()[1])
                if entry.startswith("Pss:"):
                    pss += int(entry.split()[1])
            for children in (proc / "task").glob("*/children"):
                pending.extend(map(int, children.read_text().split()))
        except (FileNotFoundError, ProcessLookupError):
            continue  # Exited during this sample. GNU time still records its high water mark.
    return rss, pss


def invoke(cli, manifest, output, name, million):
    args = [cli, "--manifest", manifest, "--output", output]
    work = output.parent
    high_water = work / "time.txt"
    timer = shutil.which("time")
    if timer:
        args = [timer, "-o", high_water, "-f", "%M"] + args
    input_bytes = sum(p.stat().st_size for p in manifest.parent.iterdir() if p.is_file())
    rss = pss = samples = 0
    start = time.monotonic()
    with (work / "stdout").open("wb") as stdout, (work / "stderr").open("wb") as stderr:
        with subprocess.Popen(args, cwd=work, stdout=stdout, stderr=stderr) as process:
            if million:
                while process.poll() is None:
                    r, p = tree_kib(process.pid)
                    if r:
                        samples += 1
                        rss, pss = max(rss, r), max(pss, p)
                    time.sleep(0.01)
            code = process.wait()
    elapsed = time.monotonic() - start
    peak = int(high_water.read_text().splitlines()[-1]) * 1024 if timer else None
    result = dict(case=name, exit_code=code, wall_s=elapsed, input_bytes=input_bytes,
                  output_bytes=sum(p.stat().st_size for p in output.rglob("*") if p.is_file()),
                  max_rss_bytes=peak, tree_samples=samples, tree_rss_bytes=rss * 1024,
                  tree_pss_bytes=pss * 1024)
    with Path("trace-real-costs.jsonl").open("a", encoding="utf-8") as stream:
        print(json.dumps(result), file=stream)
    # Remote builds retain the test log even when the build tree is discarded.
    print("CLI", json.dumps(result), (work / "stdout").read_text(encoding="utf-8").strip())
    if million:
        print("whole-process measurement", result)
        if code == 0:
            assert peak and samples and pss, "incomplete GNU time or tree evidence"
            assert max(peak, rss * 1024) <= 1_000_000_000, result
    return code, (work / "stderr").read_text(encoding="utf-8")
