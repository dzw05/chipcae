"""Run the entire manifest and retain every object row, including failed cases."""
import itertools
import gzip
import math
import json
import pathlib
import resource
import struct
import subprocess
import sys
import time

leaf = pathlib.Path(__file__).resolve().parents[1]
sys.path[:0] = [str(leaf / "fixtures"), str(leaf / "src")]
from physical_vectors import vectors
from generate import CHECKS, FAULTS, edits, manifest, mesh, parameters, prefix
from extra import boundaries, singles
from sources import inventory, reconcile, digest

if not __debug__:
    raise RuntimeError("assertions must be enabled")
exe, manifest_file, output = sys.argv[1:]
start = time.monotonic()
cases = json.loads(pathlib.Path(manifest_file).read_text())
assert cases and len({c["case_id"] for c in cases}) == len(cases)
assert len(cases) == 3471, "committed sweep incomplete"
assert cases == list(manifest())
assert set(parameters()) == set(itertools.product((2, 4, 8), (2, 4, 8), (2, 4, 8), (2, 4),
                                                  ("empty", "interior", "boundary", "cross_block")))
physical = list(vectors())
single = list(singles()) + physical + list(boundaries(physical[0]["input"]))
assert len(physical) == 20
assert {c["case_id"] for c in cases[-15:]} <= {c["case_id"] for c in single}
cases = cases[:-15] + single
assert len({c["case_id"] for c in cases}) == len(cases)
out = pathlib.Path(output)
out.mkdir(parents=True, exist_ok=True)
(out/"cases.json").write_text(json.dumps(cases))
sources = inventory()
(out/"sources.json").write_text(json.dumps(sources, ensure_ascii=False, indent=2))
assert sources["lock_sha256"] is None or sources["matched"]
assert len(sources["methods"]) == 2
assert all(f["valid"] is not False for f in sources["fixtures"].values())
for method in sources["methods"]:
    assert method["dispatch"] == "UNSUPPORTED" and method["issues"]
    if method["sha256"] is not None:
        assert method["sha256"] == method["expected_sha256"]
        assert len(method["rows"]) in (89, 165)
        keys = [(r["check_id"], r["scope"], r["component"]) for r in method["rows"]]
        assert keys == sorted(set(keys))
        for row in method["rows"]:
            assert row["method"] == method["method"]
            assert row["engineering"] == "UNVERIFIED" and row["owner"] == "Zhiwei"
            if row["status"] == "CONFLICT":
                assert row["contract"] and row["lines"]

# A matching hash alone must never authorize a fabricated capability.
sample = dict(schema="screen-checks/1", capability_version="synthetic", code_commit="0"*40,
              checks=[dict(check_id="x", scope="s", component="z", method="m")])
raw = json.dumps(sample).encode()
for sigs, expected in (([], digest(raw)), ([["m", "synthetic", "solver", digest(raw)]], "bad")):
    audit = reconcile(raw, "m", "0"*40, expected, 1, sigs)
    assert any("signatures" in s for s in audit["issues"])
    assert ("digest mismatch" in audit["issues"]) == (expected == "bad")
results = []
required = {"case_id", "object_id", "expected", "actual", "status",
            "reason", "missing_reason", "difference", "unit"}
stats = dict(exchange_B=0, input_B=0, cells=0, faces=0, check_s=0, solve_calls=0,
             failure_s=0, groups=0, generation_s=0, subprocess_s=0)
objects = gzip.open(out/"objects.jsonl.gz", "wb", compresslevel=1)


def verify(case, report, base):
    matches = [i for i in report["items"] if i["check_id"] == case["check_id"]]
    assert matches and all(required <= i.keys() for i in matches)
    assert all(i["status"] == case["expected"] for i in matches)
    assert all(i["case_id"] == case["case_id"] for i in report["items"])
    assert report["retain_baseline"] and not report["eligible"] and report["solve_calls"] == 0
    cid = case["case_id"]
    items = {i["check_id"]: i for i in report["items"]}
    if case["expected"] == "PASS":
        assert report["implementation"] == "PASS"
        assert set(items) == {*CHECKS, "engineering"}
        assert all(items[c]["objects"] and items[c]["status"] == "PASS" for c in CHECKS)
        balances = {r[0] for r in items["face_conservation"]["objects"]
                    if r[0].startswith("balance/") and r[2] == 0}
        assert balances == {"balance/"+str(c["cell_id"]) for c in base["cells"]}
        fields = {r[0]: r for r in items["linear_field"]["objects"]}
        assert all(fields["face/"+str(f["face_id"])][2] == f["flux"] for f in base["faces"])
        assert all(fields["temperature/"+str(c["cell_id"])][2] == c["temperature"]
                   for c in base["cells"])
        if cid.startswith("physical-") and len(base["faces"]) == 6:
            assert [fields[f"face/{i}"][2] for i in range(6)] == [8, -8, 32, -32, 128, -128]
        if "fixture" in case:
            if "-r2-boundary-" in cid:
                assert fields["center/0"][2] == 307 and fields["center/0"][-1] == [0.5]*3
            tiles = [r for r in items["coverage"]["objects"] if r[0].startswith("tile/")]
            endpoints = [set() for _ in range(3)]
            for cell in base["cells"]:
                for i, v in enumerate(cell["box"]):
                    endpoints[i % 3].add(v)
            assert len(tiles) == math.prod(len(e)-1 for e in endpoints)
            assert all(r[2] == [1, 1] and len(r[-1][-1]) == 1 for r in tiles)
            assert len({r[0] for r in tiles}) == len(tiles)
            assert len([r for r in items["face_conservation"]["objects"]
                        if r[0].endswith("/jump")]) == sum(f["right"] is not None for f in base["faces"])
            assert {p["baseline_id"] for p in report["comparisons"]} == {"whole_layer", "full_domain"}
            for pair in report["comparisons"]:
                assert pair["max_abs_K"] == 0 and len(pair["probes"]) == len(base["cells"])
                assert pair["real_temperature"] is None and all(p[3] == 0 for p in pair["probes"])
            areas = [r[2] for r in items["transition_area"]["objects"] if r[0].startswith("child/")]
            assert areas == [4/len(base["fine_faces"])]*len(base["fine_faces"])
    if case["expected"] == "FAIL" and case["check_id"] != "engineering":
        bad = [r for r in matches[0]["objects"] if r[5] == "FAIL"]
        assert bad
        if cid.endswith("local_errors_cancel_globally"):
            assert len([r for r in bad if r[0].startswith("balance/")]) == 2
        if cid.endswith(("missing_child", "duplicate_child", "-missing", "-duplicate")):
            assert any(r[6] in ("gap", "overlap") and len(r[-1]) == 4 for r in bad)
        if cid == "extra-lost_child":
            assert any(r[0].startswith("parent/") and r[6] == "gap" for r in bad)
        if cid.endswith("wrong_adjacency"):
            assert any("adjacency" in r[6] for r in bad)
        if cid.endswith("duplicate_block"):
            assert report["status"] == "INPUT_INVALID"
    if case["check_id"] == "engineering":
        item = matches[0]
        assert item["missing_reason"] and item["dispatch"] == "UNSUPPORTED"
        gates = {r[0]: r for r in item["gates"][0]["objects"]}
        if "gate" in case:
            key = case["gate"]
            assert gates[key][5] == ("FAIL" if case["expected"] == "FAIL" else
                                     "UNVERIFIED" if cid == "gate-zero-rule" else "PASS")
            if cid == "gate-cancel":
                assert gates["xmax"][5] == "FAIL"
        if cid.startswith("roundtrip-") or cid in ("extra-subnormal", "extra-signed_zero"):
            assert struct.pack("d", gates["xmin"][2]) == struct.pack("d", base["metrics"]["xmin"])
        if cid == "extra-actual_flux":
            assert any(row[0].startswith("diag3/") and row[5] == "FAIL" for row in gates.values())
        if cid.startswith("evidence-"):
            if cid == "evidence-missing_lock":
                assert "missing lock" in item["missing_reason"]
            if cid == "evidence-digest_mismatch":
                assert "digest mismatch" in item["missing_reason"]
            assert len(report["comparisons"]) == 2
            for p in report["comparisons"]:
                assert p["real_temperature"] is None and p["benefit"] == "UNVERIFIED"
                assert p["retain_baseline"] and not p["eligible"] and len(p["costs"]) == 12
                full = p["baseline_id"] == "full_domain"
                if cid == "evidence-missing_stage":
                    assert not p["complete_costs"] and p["costs"]["exit_s"]["difference"] is None
                if cid == "evidence-different_threads" and not full:
                    assert all(c["difference"] is None for c in p["costs"].values())
                else:
                    assert p["costs"]["rss_B"]["difference"] == (-128 if full else -64)


def execute(group, args, data, base, size):
    then = time.monotonic()
    run = subprocess.run([exe, *args], input=data, capture_output=True, timeout=10, check=False)
    elapsed = time.monotonic()-then
    stats["subprocess_s"] += elapsed
    stats["input_B"] += size
    stats["exchange_B"] += size + len(run.stdout)
    lines = run.stdout.splitlines()
    objects.write(run.stdout)
    for i, case in enumerate(group):
        error = None
        report = {}
        try:
            assert run.returncode == 0 and len(lines) == len(group)
            report = json.loads(lines[i])
            stats["check_s"] += report.get("check_s", 0)
            stats["solve_calls"] += report["solve_calls"]
            if case["expected"] in ("FAIL", "INPUT_INVALID"):
                stats["failure_s"] += report.get("check_s", 0)
            verify(case, report, base)
        except (ValueError, AssertionError, KeyError, TypeError, IndexError):
            import traceback
            error = traceback.format_exc(limit=2) + run.stderr.decode(errors="replace")[:256]
            if sum(not r["passed"] for r in results) < 3:
                print(case["case_id"], error, str(report)[:300], flush=True)
        results.append(dict(case_id=case["case_id"], expected=case["expected"],
                            check_id=case["check_id"], actual=report.get("status"),
                            exit_code=run.returncode, passed=error is None, error=error,
                            object_line=len(results)+1, check_s=report.get("check_s")))


for n, params in enumerate(parameters()):
    then = time.monotonic()
    base = mesh(*params)
    group = cases[n*16:n*16+16]
    changes = edits(base)
    assert set(changes) == set(FAULTS)
    batch = dict(base=base, cases=[dict(case_id=c["case_id"], edits=changes.get(
        c["case_id"][len(prefix(params))+1:], [])) for c in group])
    file = out/(prefix(params)+".json")
    size = file.write_bytes(json.dumps(batch, separators=(",", ":")).encode())
    stats["cells"] += len(base["cells"])
    stats["faces"] += len(base["faces"])
    stats["generation_s"] += time.monotonic()-then
    execute(group, ["--batch", str(file)], None, base, size)
    stats["groups"] += 1
for case in single:
    data = case.get("raw_input", json.dumps(case["input"])).encode()
    execute([case], [case["case_id"]], data, case["input"], len(data))
objects.close()
assert stats["groups"] == 216 and stats["solve_calls"] == 0
assert {r["case_id"] for r in results} == {c["case_id"] for c in cases}
(out / "results.json").write_text(json.dumps(results, indent=2))
failed = sum(not r["passed"] for r in results)
stats["wall_s"] = time.monotonic()-start
stats["peak_rss_B"] = max(resource.getrusage(who).ru_maxrss for who in
                          (resource.RUSAGE_SELF, resource.RUSAGE_CHILDREN)) * (
                              1 if sys.platform == "darwin" else 1024)
stats["rss_scope"] = "max of driver and individual children"
stats["pss_B"] = None
stats["pss_missing_reason"] = "unavailable on macOS" if sys.platform == "darwin" else "external sampling required"
summary = dict(implementation="FAIL" if failed else "PASS", engineering="UNVERIFIED",
               eligible=False, retain_baseline=True, executed=len(results), failed=failed,
               owner="Zhiwei", missing_reason=sources["missing_reason"], dispatch="UNSUPPORTED",
               positive_cases=216*4, injected_cases=216*12,
               boundary_cases=sum("gate" in c for c in cases),
               measurements=stats, source_rows=sum(len(m["rows"]) for m in sources["methods"]))
(out / "summary.json").write_text(json.dumps(summary, indent=2))
print(json.dumps(summary))
if failed:
    print("ASSERTION: required check items absent or incorrect")
sys.exit(bool(failed))
