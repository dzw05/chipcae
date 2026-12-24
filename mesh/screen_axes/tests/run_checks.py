"""Run all acceptance branches, retaining failure costs in the CTest build tree."""

import json
from pathlib import Path
import resource
import subprocess
import sys
import time

LEAF = Path(__file__).resolve().parents[1]
REQUIRED = set("""
transpose_control cell_order inverse_dof neighbours mandatory_axes physical_layer_order nonuniform_f8 spot_edges
allocation_control below_cap at_cap above_cap reservation budget zero_x zero_y zero_z
xy_overflow xyz_overflow id_narrowing byte_overflow valid_counts
coverage_controls coverage full_replacement invalid_topology staggered_gaps strip_cursor_regression
long_axis_over_cap fragmented_sweep
footprint_pitch die_pitch block_fraction layer_depth cross_die_spot_id nan_power inf_spot enclosed_overlap
duplicate_die duplicate_layer duplicate_material duplicate_spot empty_id duplicate_block
descending_blocks zero_id negative_id fractional_id floating_id string_id boolean_id unsafe_id
no_dies no_layers no_materials layer_material die_layer die_material block_layer block_material
zero_width negative_height zero_thickness nonfinite_extent nan_rect outside_block outside_die
outside_spot block_overlap die_overlap block_die_overlap legal_contact nan_axis inf_axis
duplicate_axis descending_axis outside_axis volume_underflow
scalar_zero scalar_nan diag_negative diag_inf diag_length off_diagonal unknown_tensor
layer_xy inlayer_refined GLOBAL_STRUCTURED block_evidence null_evidence scalar_evidence
diag3_evidence legacy_scalar tensor_order spot_intersection clipped_spot touching_spot
""".split())


def parse_cases(output):
    cases = {}
    for line in output.splitlines():
        name, status, size, assertions, ns, rss, detail = line.split("\t", 6)
        if name in cases or status not in ("PASS", "FAIL"):
            raise ValueError(f"duplicate or skipped case {line}")
        if status == "PASS" and int(assertions) < 1:
            raise ValueError(f"no assertions for {name}")
        cases[name] = dict(status=status, input_size=int(size), assertions=int(assertions),
                           wall_ns=int(ns), process_peak_rss_bytes=int(rss), exchange_bytes=0,
                           detail=detail)
    if not cases or cases.keys() != REQUIRED:
        raise ValueError(f"mandatory case mismatch {sorted(REQUIRED ^ cases.keys())}")
    return cases


def main(executable, generator, config, build_root):
    root = Path.cwd()
    golden = root / "standalone.txt"
    linked = root / "linked.txt"
    for path in (golden, linked):
        path.unlink(missing_ok=True)
    stages = {}
    cases = {}

    def stage(name, action):
        start = time.monotonic_ns()
        try:
            action()
            status = "PASS"
            detail = ""
        except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
            status = "FAIL"
            detail = str(exc)
        stages[name] = dict(status=status, detail=detail, wall_ns=time.monotonic_ns()-start)
        print(name, status, detail, flush=True)

    def standalone():
        result = subprocess.run([executable, golden], capture_output=True, text=True)
        if result.stderr:
            print(result.stderr, file=sys.stderr)
        cases.update(parse_cases(result.stdout))
        failed = 0
        for name, case in cases.items():
            if case["status"] == "FAIL":
                failed += 1
                print(f"FAIL {name}   {case['detail']}")
            else:
                print(f"PASS {name}   {case['assertions']} assertions")
        if result.returncode or failed:
            raise RuntimeError(f"{failed}/{len(cases)} cases failed, exit {result.returncode}")

    def path_check():
        subprocess.run(["cmake", f"-Dbuild_root={build_root}", "-P",
                        LEAF / "tests/check_build_path.cmake"], check=True)

    def consumer():
        build = root / "consumer-build"
        subprocess.run(["cmake", "-S", root / "consumer-src", "-B", build, "-G", generator,
                        f"-Dleaf={LEAF}", f"-Dfixtures={root / 'vectors'}",
                        f"-DCMAKE_BUILD_TYPE={config}", "-DCHIPCAE_WARNINGS_AS_ERRORS=ON"],
                       check=True)
        subprocess.run(["cmake", "--build", build, "-j2"], check=True)
        subprocess.run([build / "consumer", linked], check=True)
        if not golden.stat().st_size or golden.read_bytes() != linked.read_bytes():
            raise RuntimeError("consumer plan differs from standalone golden")

    stage("synthetic", standalone)
    stage("construction_path", path_check)
    stage("add_subdirectory", consumer)
    passed = all(s["status"] == "PASS" for s in stages.values())
    # The remote build collects the CTest log. Retain measurements there
    # as well as in the build tree, separate from compiler child peaks.
    for name in ("below_cap", "at_cap", "above_cap", "long_axis_over_cap", "fragmented_sweep"):
        if name in cases:
            print(name, json.dumps(cases[name]))
    print("Stage wall times (ns)", {k: s["wall_ns"] for k, s in stages.items()})
    report = {
        "synthetic_functional": "PASS" if passed else "FAIL",
        "cases": cases, "stages": stages,
        "fixture_bytes": sum(p.stat().st_size for p in (LEAF / "fixtures").glob("*.json")),
        "comparison_bytes": sum(p.stat().st_size for p in (golden, linked) if p.exists()),
        "exchange_bytes": 0,  # typed, in-process planner calls
        "child_peak_rss_bytes": resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss * 1024,
        "eligible": False,
        "engineering": "UNVERIFIED",
        "resource_acceptance": "UNVERIFIED",
        "pending": {
            "owner": "Zhiwei",
            "checker": "I25 v3.2 signoff.md:126-133, checker-lock.md:93-95",
            "capacity": "screen-checks-struct.json draft_index 24",
            "binding": "screen-checks-struct.json draft_index 13-17",
            "full_process_rss_and_speed": "contract-draft.md:125, screen-checks-struct.json draft_index 197-198",
            "auxiliary_tolerances": "32c09f2b desktop/tests/viewer_test.cpp:1459 (scope unresolved)",
            "method_evidence": ["screen-checks-struct.json", "screen-checks-hmm.json"],
        },
    }
    (root / "screen_mesh_axes.json").write_text(json.dumps(report, indent=2)+"\n",
                                               encoding="utf-8")
    print(f"Synthetic functional {report['synthetic_functional']}, engineering and full-process "
          "resources UNVERIFIED, eligible=false")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
