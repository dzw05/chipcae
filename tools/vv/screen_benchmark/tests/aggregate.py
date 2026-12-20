# SPDX-License-Identifier: Apache-2.0
"""One CTest entry; every subtest executes, failures never turn into skips."""
import argparse
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import unittest


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--float-vectors", type=Path, required=True)
    parser.add_argument("--numerical", type=Path, required=True)
    args = parser.parse_args()
    os.environ["SCREEN_VV_NUMERICAL"] = str(args.numerical.resolve())
    args.output.mkdir(parents=True, exist_ok=True)
    os.environ["SCREEN_VV_OUTPUT"] = str(args.output.resolve())
    # Run C++20 binary64 oracle, independently checking exact boundary representation.
    process = subprocess.run([str(args.float_vectors.resolve())], capture_output=True, text=True, check=True)
    vectors = json.loads(process.stdout)
    expected = [v for t in (3e-10, 1e-8, 1e-9, 1e-6, 1e-5, 1e-12, 1.8, 0.1)
                for v in (math.nextafter(t, 0), t, math.nextafter(t, math.inf))]
    if len(vectors) != len(expected):
        raise AssertionError("Incomplete C++ boundary oracle")
    for vector, value in zip(vectors, expected):
        bits = struct.unpack(">Q", struct.pack(">d", value))[0]
        if int(vector["bits"], 16) != bits or struct.pack(">d", vector["value"]) != struct.pack(">d", value):
            raise AssertionError("C++/Python binary64 boundary disagreement")
    modules = ("test_mutations", "test_generation", "test_replay", "test_checks", "test_runtime", "test_rework", "test_controls")
    suites = [unittest.defaultTestLoader.loadTestsFromName(module) for module in modules]
    counts = {name: suite.countTestCases() for name, suite in zip(modules, suites)}
    # Preserve required acceptance branches even if another suite remains nonempty.
    required = {
        "test_rework": {"test_branch_first_response_is_durable", "test_comparison_covers_interactive_versions"},
        "test_controls": {"test_invalid_controls_never_solve"},
        "test_mutations": {"test_detect_" + name for name in
                           ("stale_rhs", "stale_K", "swapped_indexing", "wrong_units",
                            "mirrored_flux", "missing_die", "tampered_evidence")}
                          | {"test_duplicate_evidence_keys_rejected_before_parsing_can_hide_them"},
        "test_generation": {"test_seed_reproduces_input_bytes_and_twenty_versions",
                            "test_non_square_all_cells_and_inverse_permutations"}
                           | {f"test_batch_{n}_{g}" for n in (32, 64)
                              for g in ("same_operator", "changed_operator", "mixed")},
        "test_replay": {"test_incremental_same_discretization_scalar",
                        "test_incremental_same_discretization_diag3",
                        "test_online_freeze_before_reconstruction_and_next_delivery",
                        "test_commuting_edit_paths_match_full_reconstruction",
                        "test_batch_identity_grouping_checks_each_rhs_and_recovered_field"},
        "test_checks": {"test_layered_1d_independent_thermal_resistance",
                        "test_diag3_affine_checks_each_face_flux",
                        "test_mms_three_consecutive_refinements_and_observed_order",
                        "test_report_costs_estimator_qualification_and_gaps"}
                       | {f"test_error_and_total_cost_{kind}" for kind in
                          ("interlayer_oblique_gradient", "layered_1d", "local_source", "local_refinement")},
    }

    def names(suite):
        found = set()
        for test in suite:
            if isinstance(test, unittest.TestSuite):
                found.update(names(test))
            else:
                found.add(test.id().rsplit(".", 1)[-1])
        return found

    for name, suite in zip(modules, suites):
        missing = required.get(name, set()) - names(suite)
        if missing:
            raise AssertionError(f"Required acceptance branches missing: {name}: {sorted(missing)}")
    if not all(counts.values()):
        raise AssertionError(f"Empty required suite: {counts}")
    result = unittest.TextTestRunner(verbosity=2).run(unittest.TestSuite(suites))
    summary = {"schema": "screen-benchmark-tdd/1", "executed": result.testsRun,
               "discovered_by_suite": counts, "failures": len(result.failures),
               "errors": len(result.errors), "skipped": len(result.skipped),
               "boundary_oracle_vectors": len(vectors),
               "acceptance_status": "PASS" if result.wasSuccessful() and not result.skipped else "FAIL",
               "formal_product_acceptance": False}
    (args.output / "tdd-summary.json").write_text(json.dumps(summary, indent=2)+"\n")
    print(json.dumps(summary), flush=True)
    return 0 if result.wasSuccessful() and not result.skipped and result.testsRun == sum(counts.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
