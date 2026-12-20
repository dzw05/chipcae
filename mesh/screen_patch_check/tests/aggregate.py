"""Execute every committed vector, retaining failures rather than stopping early."""
import json
import pathlib
import subprocess
import sys
from physical_vectors import vectors

exe, manifest, output = sys.argv[1:]
cases = json.loads(pathlib.Path(manifest).read_text())
assert cases and len({c["case_id"] for c in cases}) == len(cases)
assert len(cases) == 3471, "committed sweep incomplete"
cases += list(vectors())
out = pathlib.Path(output)
out.mkdir(parents=True, exist_ok=True)
results = []
for case in cases:
    run = subprocess.run([exe], input=case.get("raw_input", json.dumps(case["input"])), text=True,
                         capture_output=True, timeout=10, check=False)
    try:
        report = json.loads(run.stdout)
        matches = [i for i in report["items"]
                   if i["check_id"] == case["check_id"]]
        required = {"case_id", "object_id", "expected", "actual", "status",
                    "reason", "missing_reason", "difference", "unit"}
        complete = all(required <= i.keys() for i in matches)
        passed = run.returncode == 0 and bool(matches) and complete and all(
            i["status"] == case["expected"] for i in matches)
    except (ValueError, KeyError, TypeError):
        passed = False
    results.append(dict(case_id=case["case_id"], expected=case["expected"],
                        check_id=case["check_id"], actual=run.stdout,
                        exit_code=run.returncode, passed=passed))
assert {r["case_id"] for r in results} == {c["case_id"] for c in cases}
(out / "results.json").write_text(json.dumps(results, indent=2))
failed = sum(not r["passed"] for r in results)
summary = dict(implementation="FAIL" if failed else "PASS", engineering="UNVERIFIED",
               eligible=False, retain_baseline=True, executed=len(results), failed=failed)
(out / "summary.json").write_text(json.dumps(summary, indent=2))
print(json.dumps(summary))
if failed:
    print("ASSERTION: required check items absent or incorrect; checker returned UNIMPLEMENTED")
sys.exit(bool(failed))
