"""Read-only reconciliation of frozen references. No execution authority."""
import hashlib
import json
import os
import subprocess
from functools import lru_cache
from pathlib import Path

LOCK = "a1f6495a5c1ad82958959a2f1c665573ea34f5655435116532a2e0baefe73769"
METHODS = {
    "struct": ("cc_struct_tpfa/1", "32c09f2b7d41744d7aa95f3cb7c1c9607604b196",
               "b3018a272d53166f90fbb9db0cbfbfb49ccef54219e8d8454852cc1cf5f5b74f", 165),
    "hmm": ("fvm_hmm_face/1", "b816c3afccc27b9d5f6a6377c361361d16cbc122",
            "e014fd5753cc87ce44fed7736dc09fdbaee22ca8dab5faf3d75cd574fb3f44f3", 89),
}
ROOT = Path(__file__).resolve().parents[3]
FIELDS = ("method checker_version source_version file_sha256 symbol lines check_id scope "
          "component quantity unit precision reduction formula operator threshold zero_rule "
          "boundary_vectors status").split()


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def unique(pairs):
    if len(pairs) != len(dict(pairs)):
        raise ValueError("duplicate JSON key")
    return dict(pairs)


@lru_cache(None)
def source_sha(commit, path):
    if not path or not isinstance(path, str):
        return None
    p = subprocess.run(["git", "show", commit+":"+path], cwd=ROOT,
                       capture_output=True, check=False)
    return digest(p.stdout) if p.returncode == 0 else None


def reconcile(raw, method, commit, expected, count, signatures=()):
    reasons, rows = [], []
    actual = digest(raw)
    doc = json.loads(raw, object_pairs_hook=unique)
    version = doc["capability_version"]
    if actual != expected:
        reasons.append("digest mismatch")
    if (set(doc) != {"schema", "code_commit", "checks", "capability_version"} or
            doc["schema"] != "screen-checks/1" or doc["code_commit"] != commit or
            len(doc["checks"]) != count or not doc["checks"]):
        reasons.append("wrong schema, version anchor or row count")
    if not version or version == "UNVERIFIED":
        reasons.append("unsigned capability")
    wanted = sorted((method, version, role, actual) for role in ("solver", "verification"))
    if sorted(map(tuple, signatures)) != wanted:
        reasons.append("missing or mismatched external signatures")
    previous = ()
    for check in doc["checks"]:
        row = {name: check.get(name) for name in FIELDS}
        key = tuple(row[k] for k in ("check_id", "scope", "component"))
        issues = []
        if key <= previous or row["method"] != method or not set(FIELDS) <= check.keys():
            issues.append("order, method or required field")
        previous = key
        sources = []
        for ref in [check]+check.get("references", []):
            path = ref.get("file")
            sha = source_sha(commit, path)
            lines = ref.get("lines") or ""
            if (ref.get("source_version") != commit or not sha or
                    sha != ref.get("file_sha256") or not lines.startswith(str(path)+":")):
                issues.append("source unavailable or mismatch")
            sources.append(dict(lines=lines, symbol=ref.get("symbol"), measured_sha256=sha,
                                expected_sha256=ref.get("file_sha256")))
        if (not row["boundary_vectors"] or row["checker_version"] == "UNVERIFIED"
                or row["status"] != "VERIFIED"):
            issues.append(check.get("missing") or "independent review and vectors missing")
        row.update(owner="Zhiwei", capability_version=version, sources=sources,
                   contract=check.get("contract"), missing_reason=issues+reasons,
                   engineering="UNVERIFIED")
        rows.append(row)
    return dict(method=method, code_commit=commit, sha256=actual, expected_sha256=expected,
                capability_version=version, issues=reasons, rows=rows, dispatch="UNSUPPORTED")


def inventory():
    root = Path(os.environ.get("PATCH_CHECK_HANDOFF", ROOT.parent / "handoff"))
    lock = root / "codex-1219/n0-contract-v3/checker-lock.md"
    actual = digest(lock.read_bytes()) if lock.is_file() else None
    result = dict(lock_sha256=actual, expected_sha256=LOCK, matched=actual == LOCK,
                  owner="Zhiwei", engineering="UNVERIFIED", methods=[],
                  missing_reason="unsigned methods, real integration and local limits")
    for name, spec in METHODS.items():
        path = root / "codex-1220/screen-checks-evidence" / f"screen-checks-{name}.json"
        if path.is_file():
            method = reconcile(path.read_bytes(), *spec)
        else:
            method = dict(method=spec[0], expected_sha256=spec[2], sha256=None,
                          issues=["missing inventory"], dispatch="UNSUPPORTED", rows=[])
        result["methods"].append(method)
    result["gates"] = [
        dict(check_id=name, lines=f"checker-lock.md:{line}", file_sha256=LOCK,
             symbol=name, operands=operands, unit=unit, reduction=norm,
             operator=op, threshold=threshold, zero_rule=zero, owner="Zhiwei")
        for name, line, operands, unit, norm, op, threshold, zero in (
            ("original_relative", 22, "residual / RHS", "1", "L2", "<=", "3e-10", "native branch"),
            ("max_cell_abs", 23, "outward - cell source", "W", "max abs", "<", "1e-8", "absolute"),
            ("global_abs", 24, "boundary - input", "W", "abs", "<", "1e-9", "absolute"),
            ("adiabatic_abs", 25, "side outflow - 0", "W", "per-side abs", "<", "1e-9", "absolute"),
            ("native", 26, "residual vs RHS * rtol", "W", "L2", "<=", "configured", "native branch"),
            ("copper_nonzero", 60, "cell or layer vs layout", "1", "relative", "<=", "1e-12", "exact zero"),
            ("copper_zero", 60, "volume vs zero", "m3", "abs", "<=", "0", "exact zero"),
            ("mms_order", 65, "three-level temperature order", "1", "L2", ">=", "1.8", "no division"),
            ("anisotropy_residual", 66, "true residual", "1", "relative", "<=", "3e-10", "native branch"),
            ("iteration_growth", 67, "iterations vs fixed baseline", "1", "ratio", "<=", "1.5", "UNVERIFIED"),
            ("layer_temperature", 68, "temperature vs layered", "K", "max abs", "<=", "1e-6", "absolute"),
            ("same_grid_temperature", 68, "temperature vs high precision", "K", "max abs", "<=", "1e-5", "absolute"),
            ("diag3", 64, "face vs affine", "1", "per-face relative", "<=", "1e-9", "UNVERIFIED"),
            ("affine", 68, "face vs affine", "1", "per-face relative", "<=", "1e-6", "UNVERIFIED"),
            ("near_zero", 68, "face vs affine", "W", "abs", "<=", "1e-10", "absolute"))]
    result["fixtures"] = {}
    fixtures = root / "codex-1219/critical-path-code/fixtures"
    for name in ("case-v3.json", "non-square-index.json"):
        path = fixtures / name
        if path.is_file():
            raw = path.read_bytes()
            source = json.loads(raw, object_pairs_hook=unique)
            if name == "case-v3.json":
                valid = (source["schema"] == "chipcae.screen-case/1" and
                         any(d["power_W"] == 0 and not d["spots"] for d in source["dies"]))
            else:
                valid = ((source["nx"], source["ny"], source["nz"]) == (2, 3, 4) and
                         {(c["i"], c["j"], c["k"], c["v3下标"]) for c in source["索引对照"]} ==
                         {(i,j,k,(j*2+i)*4+k) for j in range(3) for i in range(2) for k in range(4)})
            result["fixtures"][name] = dict(sha256=digest(raw), valid=valid)
        else:
            result["fixtures"][name] = dict(sha256=None, valid=None, missing_reason="not mounted")
    return result
