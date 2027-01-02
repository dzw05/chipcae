"""Origins are display labels; immutable result/field/byte bindings still apply.

Independent policy tests: never regenerate or alter the frozen acceptance vectors.
"""
import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from acceptance import manifest, pointer, require


def encoded(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"), allow_nan=False)


def reencode(envelope):
    envelope["raw"] = encoded(envelope["payload"])
    envelope["result_hash"] = hashlib.sha256(envelope["raw"].encode()).hexdigest()


class NumberToken(str):
    """An original JSON number lexeme, distinct from a JSON string."""


def numeric_snapshot(raw):
    value = json.loads(raw, parse_int=NumberToken, parse_float=NumberToken)
    tokens, bits = {}, {}

    def visit(node, path):
        if isinstance(node, NumberToken):
            tokens[path] = node.encode("ascii")
            bits[path] = struct.pack(">d", float(node))
            return ["number"]
        if isinstance(node, dict):
            return {k: visit(v, path + "/" + k) for k, v in node.items()}
        if isinstance(node, list):
            return [visit(v, path + "/" + str(i)) for i, v in enumerate(node)]
        return ["literal", node]

    shape = visit(value["comparison"]["dies"], "/comparison/dies")
    require(bool(tokens), "numeric comparison must not be vacuous")
    return tokens, bits, shape


def prepare(work, fixtures):
    # Refuse reuse so a rerun cannot silently erase earlier failure evidence.
    work.mkdir()
    for name in ("case-v3.json", "non-square-index.json", "section-6-1.json", "source.json"):
        shutil.copyfile(fixtures / name, work / name)
    for rid in ("R01", "R02"):
        (work / (rid + ".bin")).write_bytes(b"abc")
    (work / "index.json").write_text("{\"published\":[\"R01\",\"R02\"]}\n")
    (work / "ledger.json").write_text("{\"heat_calls\":2,\"next_result\":3}\n")


def invoke(driver, request, work, stem):
    data = encoded(request).encode()
    (work.parent / (stem + ".request.json")).write_bytes(data)
    proc = subprocess.run([str(driver)], input=data, capture_output=True, cwd=work,
                          timeout=5, check=False,
                          env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"))
    (work.parent / (stem + ".stdout")).write_bytes(proc.stdout)
    (work.parent / (stem + ".stderr")).write_bytes(proc.stderr)
    require(proc.returncode == 0, f"{stem}: adapter rc={proc.returncode}: {proc.stderr!r}")
    value = json.loads(proc.stdout)
    require(isinstance(value, dict), "response must be an object")
    for key in ("solver_calls", "result_id_allocations"):
        observed = pointer(value, "/observations/" + key)
        require(type(observed) is int and observed == 0, "unexpected " + key)
    return value, proc.stdout


def protected(before, work, writes):
    after = manifest(work)
    require(all(after.get(p) == h for p, h in before.items()),
            "protected input/index/ledger/attachment bytes changed")
    created = set(after) - set(before)
    require(all(p.startswith("comparison/") for p in created), "output escaped comparison")
    require(bool(created) == writes, f"unexpected persistent output: {sorted(created)}")


def rejected(value, path, reason):
    diagnostics = value.get("diagnostics")
    require(isinstance(diagnostics, list) and len(diagnostics) == 1, "one diagnostic required")
    diagnostic = diagnostics[0]
    require(diagnostic.get("code") == "INTEGRITY_FAILED", "expected INTEGRITY_FAILED")
    require(diagnostic.get("pointer") == path, f"wrong pointer: {diagnostic}")
    for key in ("reason", "object"):
        require(isinstance(diagnostic.get(key), str) and diagnostic[key].strip(),
                "missing attribution: " + key)
    require(diagnostic["reason"] == reason, f"wrong integrity reason: {diagnostic}")
    require(not {"comparison", "assessment_bytes", "evidence"}.intersection(value),
            "rejection returned success fields")


def accepted(driver, request, work, stem):
    before = manifest(work)
    value, raw = invoke(driver, request, work, stem)
    require("diagnostics" not in value, f"comparison rejected: {value}")
    require(json.loads(value["assessment_bytes"]) == value["comparison"], "assessment view differs")
    require(value["comparison"]["right"]["result_hash"] ==
            request["source"]["results"]["R02"]["result_hash"], "stale right receipt digest")
    scope = hashlib.sha256((request["project_id"] + "/" + request["comparison_id"]).encode()).hexdigest()
    store = work / "comparison" / scope
    require((store / "comparison.json").read_bytes() == value["assessment_bytes"].encode(),
            "persisted assessment bytes differ")
    for filename, key in (("evidence.json", "evidence_hash"), ("record.json", "store_hash")):
        require(hashlib.sha256((store / filename).read_bytes()).hexdigest() == value[key],
                "persisted digest differs: " + filename)
    require(json.loads((store / "evidence.json").read_bytes()) == value["evidence"],
            "persisted evidence differs")
    # Codec readback checks the assessment preimage hash without copying its canonicalizer.
    readback, _ = invoke(driver, dict(op="read_comparison", raw=value["assessment_bytes"]),
                         work, stem + "-readback")
    require("diagnostics" not in readback and readback["comparison"] == value["comparison"],
            "assessment hash/readback invalid")
    protected(before, work, True)
    return value, raw


def main():
    parser = argparse.ArgumentParser()
    for name in ("driver", "fixtures", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    driver = args.driver.resolve()
    cases = json.loads((args.fixtures / "acceptance.json").read_text())
    seed = copy.deepcopy(next(c["request"] for c in cases if c["name"] ==
                             "old_point_cools_new_peak_heats_and_zero_power_neighbor"))
    args.output.mkdir(parents=True, exist_ok=True)
    args.output = Path(tempfile.mkdtemp(prefix="run-", dir=args.output))
    print(f"Evidence: {args.output}", flush=True)
    rows = []
    baseline = None

    def request_for(name):
        request = copy.deepcopy(seed)
        request.update(comparison_id="origins-policy-" + name, workspace=".", output_dir="comparison")
        return request

    def positive():
        nonlocal baseline
        work = args.output / "baseline"
        prepare(work, args.fixtures)
        baseline, baseline_raw = accepted(driver, request_for("baseline"), work, "baseline")
        work = args.output / "origins_label_only_preserves_numeric_bytes"
        prepare(work, args.fixtures)
        request = request_for(work.name)
        envelope = request["source"]["results"]["R02"]
        envelope["payload"]["probes"][0]["origins"] = ["wrong-origin"]
        reencode(envelope)
        value, raw = accepted(driver, request, work, work.name)
        require(pointer(value, "/evidence/probes/0/origins") == ["wrong-origin"], "label lost")
        original = numeric_snapshot(baseline_raw)
        changed = numeric_snapshot(raw)
        require(changed[0] == original[0], "numeric JSON token bytes or paths changed")
        require(changed[1] == original[1], "numeric binary64 bytes changed")
        require(changed[2] == original[2], "die/null/missing structure changed")
        die = value["comparison"]["dies"][0]
        require(die["die_id"] == "D1", "wrong reference die")
        for key, expected in (("left_C", b"60"), ("right_C", b"58"), ("delta_K", b"-2")):
            require(changed[0]["/comparison/dies/0/old_point/" + key] == expected, "old point changed")
        require(changed[0]["/comparison/dies/0/peak_delta_K"] == b"2", "peak delta changed")
        for axis, expected in enumerate((b"3", b"-2", b"5")):
            require(changed[0][f"/comparison/dies/0/peak_shift_um/{axis}"] == expected,
                    "peak shift changed")
        for key in ("evidence_hash", "store_hash"):
            require(value[key] != baseline[key], "changed evidence retained old " + key)
        require(value["comparison"]["assessment_hash"] != baseline["comparison"]["assessment_hash"],
                "changed receipt retained old assessment hash")
        (args.output / "numeric-bytes.json").write_text(json.dumps({
            "json_tokens": {p: v.decode("ascii") for p, v in changed[0].items()},
            "binary64_hex": {p: v.hex() for p, v in changed[1].items()},
            "shape": changed[2]}, indent=2) + "\n")

    def negative(name, mutation, path, reason):
        work = args.output / name
        prepare(work, args.fixtures)
        request = request_for(name)
        mutation(request, work)
        before = manifest(work)
        value, _ = invoke(driver, request, work, name)
        rejected(value, path, reason)
        protected(before, work, False)

    def binding(request, work):
        request["source"]["results"]["R02"]["binding"]["result_id"] = "R99"

    def index_identity(request, work):
        obj = request["source"]["results"]["R02"]
        obj["payload"]["result_id"] = obj["binding"]["result_id"] = "R99"
        reencode(obj)

    def source_identity(request, work):
        require(baseline is not None, "baseline unavailable")
        comparison = copy.deepcopy(baseline["comparison"])
        comparison["dies"][0]["old_point"]["key"]["source_result_id"] = "R99"
        # Re-sign the altered preimage so rejection proves identity checking, not a stale hash.
        comparison.pop("assessment_hash")
        canonical, _ = invoke(driver, dict(op="canonical_bytes", raw=encoded(comparison)),
                              work, work.name + "-preimage")
        comparison["assessment_hash"] = canonical["sha256"]
        request.clear()
        request.update(op="read_comparison", raw=encoded(comparison))

    def raw_bytes(request, work):
        request["source"]["results"]["R02"]["raw"] += " "

    def digest(request, work):
        request["source"]["results"]["R02"]["result_hash"] = "0" * 64

    def raw_view(request, work):
        request["source"]["results"]["R02"]["payload"]["probes"][0]["origins"] = ["wrong-origin"]

    tests = [("origins_label_only_preserves_numeric_bytes", positive)]
    for name, mutation, path, reason in (
        ("receipt_result_binding_mismatch_rejected", binding, "/right/result_id", "immutable binding mismatch"),
        ("receipt_index_identity_mismatch_rejected", index_identity, "/right/result_id", "index identity mismatch"),
        ("comparison_source_result_id_mismatch_rejected", source_identity,
         "/dies/0/old_point/key", "probe identity mismatch"),
        ("field_attachment_bytes_replaced_rejected", lambda r, w: (w / "R02.bin").write_bytes(b"abd"),
         "/files/0/sha256", "attachment binding mismatch"),
        ("raw_original_bytes_changed_rejected", raw_bytes, "/right/result_hash", "original result hash mismatch"),
        ("receipt_digest_changed_rejected", digest, "/right/result_hash", "original result hash mismatch"),
        ("raw_view_disagreement_rejected", raw_view, "/right", "raw result and view disagree"),
    ):
        tests.append((name, lambda n=name, m=mutation, p=path, r=reason: negative(n, m, p, r)))
    for name, test in tests:
        errors = []
        try:
            test()
        except (AssertionError, ValueError, KeyError, TypeError, IndexError, OSError,
                subprocess.TimeoutExpired) as exc:
            errors.append(str(exc))
        status = "FAIL" if errors else "PASS"
        rows.append(dict(name=name, status=status, errors=errors))
        print(f"{status}: {name}: {errors}", flush=True)
    failed = sum(row["status"] == "FAIL" for row in rows)
    summary = dict(required=len(tests), executed=len(rows), passed=len(rows) - failed,
                   failed=failed, skipped=0, branches=rows)
    (args.output / "branches.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(json.dumps({k: v for k, v in summary.items() if k != "branches"}))
    return int(failed != 0)


if __name__ == "__main__":
    raise SystemExit(main())
