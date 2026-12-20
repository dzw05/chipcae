# SPDX-License-Identifier: Apache-2.0
import hashlib
from support import Acceptance, fixture


class Replay(Acceptance):
    def test_branch_undo_redo_and_reopen_replay_against_reconstruction(self):
        result = self.call("replay_scenarios", {"seed": 1218, "backend": "synthetic/1",
                           "scenarios": ["branch_from_middle", "undo_redo", "reopen"]})
        self.assertEqual(set(result["scenarios"]), {"branch_from_middle", "undo_redo", "reopen"})
        for scenario in result["scenarios"].values():
            self.assertGreater(len(scenario["versions"]), 0)
            for version in scenario["versions"]:
                self.assertLessEqual(version["native_calls"], 1)
                self.physical_pass(version)
                self.assertLessEqual(version["max_difference_from_rebuild_K"], 1e-5)
        reopen = result["scenarios"]["reopen"]
        self.assertEqual(reopen["identity"], reopen["original_identity"])
        self.assertEqual(reopen["additional_native_calls"], 0)

    def test_online_freeze_before_reconstruction_and_next_delivery(self):
        result = self.call("replay_online", {"seed": 1218, "versions": 20, "backend": "synthetic/1"})
        versions, events = result["versions"], result["events"]
        self.assertEqual(len(versions), 20)
        for index, version in enumerate(versions):
            self.assertLessEqual(version["native_calls"], 1)
            self.assertTrue(version["first_response_frozen"])
            self.assertEqual(version["reference_authorization"], "independent-synthetic-reference")
            self.assertGreaterEqual(version["reference_cost_s"], 0)
            delivery = events.index(["deliver", version["id"]])
            response = events.index(["freeze", version["id"]])
            reference = events.index(["reference", version["id"]])
            self.assertLess(delivery, response)
            self.assertLess(response, reference)
            if index + 1 < len(versions):
                self.assertLess(response, events.index(["deliver", versions[index+1]["id"]]))

    def test_repeat_identity_without_solve_conflict_without_overwrite(self):
        payload = {"case": fixture("synthetic.json"), "request_id": "r1", "backend": "synthetic/1"}
        first = self.call("execute", payload)
        snapshots = {p: hashlib.sha256(p.read_bytes()).hexdigest() for p in self.output.rglob("*") if p.is_file()}
        self.assertTrue(snapshots)
        repeat = self.call("execute", payload)
        self.assertEqual(repeat["identity"], first["identity"])
        self.assertEqual(repeat["additional_native_calls"], 0)
        payload["case"]["dies"][0]["power_W"] = 9
        conflict = self.call("execute", payload)
        self.assertEqual(conflict["status"], "CONFLICT")
        for path, digest in snapshots.items():
            self.assertEqual(hashlib.sha256(path.read_bytes()).hexdigest(), digest)

    def test_conflicting_logical_files_do_not_overwrite(self):
        result = self.call("publish_files", {"files": [["case.bin", "first"], ["case.bin", "second"]]})
        self.assertEqual(result["status"], "CONFLICT")
        self.assertNotEqual((self.output / "case.bin").read_bytes(), b"second")

    def test_commuting_edit_paths_match_full_reconstruction(self):
        result = self.call("replay_commuting", {"case": fixture("synthetic.json"),
                                               "paths": [["copper", "source_move"], ["source_move", "copper"]]})
        a, b, full = result["results"]
        self.assertEqual(a["input_bytes"], b["input_bytes"])
        self.assertEqual(a["discretization"], full["discretization"])
        self.assertEqual(b["discretization"], full["discretization"])
        for candidate in (a, b):
            self.physical_pass(candidate)
            self.assertEqual(len(candidate["temperature_K"]), len(full["temperature_K"]))
            self.assertLessEqual(max(abs(x-y) for x, y in zip(candidate["temperature_K"], full["temperature_K"])), 1e-5)

    def test_batch_identity_grouping_checks_each_rhs_and_recovered_field(self):
        result = self.call("replay_batch", {"count": 64, "group": "mixed", "backend": "synthetic/1",
                                           "paths": ["grouped", "multi_rhs", "response_combination"]})
        self.assertEqual(len(result["candidates"]), 64)
        for candidate in result["candidates"]:
            self.physical_pass(candidate)
            self.assertTrue(candidate["rhs_independently_checked"])
            self.assertTrue(candidate["recovered_field_independently_checked"])
        for group in result["groups"]:
            self.assertEqual(len({(c["operator_id"], c["dof_id"]) for c in group}), 1)
        self.assertEqual(result["combination_quantity"], "field")
        self.assertFalse(result["peaks_combined"])
        self.assertGreaterEqual(set(result["executed_paths"]), {"grouped", "multi_rhs", "response_combination"})

    def test_comparison_controls_fixed_pc_before_optimized_and_hmm_separate(self):
        result = self.call("comparison_plan", {"cells": [5000, 50000, 100000]})
        fixed = result["fixed_pc"]
        self.assertEqual({x["operator"] for x in fixed}, {"csr", "shared_face", "matrix_free"})
        self.assertEqual(len({x["pc"] for x in fixed}), 1)
        self.assertEqual(len({x["equations"] for x in fixed}), 1)
        self.assertEqual(len({x["grid"] for x in fixed}), 1)
        self.assertTrue(all(x["equations"] == "TPFA" for x in fixed))
        self.assertEqual(result["phases"], ["fixed_pc", "optimized_pc", "cross_discretization"])
        self.assertEqual(result["hmm"]["comparison_kind"], "cross_discretization")
        self.assertEqual(result["benchmark_csr"]["production_evidence"], False)
        self.assertEqual(result["cell_sizes"], [5000, 50000, 100000])
        self.assertEqual(result["factor_order"], ["fixed_copper_vary_mesh", "fixed_mesh_vary_copper", "combined"])

    def test_mesh_descriptions_do_not_execute_unsupported_capabilities(self):
        result = self.call("mesh_experiments", {"supported": ["global_structured"]})
        self.assertEqual(set(result), {"global_structured", "layerwise_structured", "layerwise_local_refinement"})
        self.assertGreater(result["global_structured"]["executed_cases"], 0)
        for method in ("layerwise_structured", "layerwise_local_refinement"):
            self.assertEqual(result[method]["status"], "UNVERIFIED")
            self.assertEqual(result[method]["native_calls"], 0)
            self.assertTrue(result[method]["missing"])

    def test_missing_production_backend_cannot_fall_back_to_synthetic(self):
        result = self.call("select_backend", {"backend": "structured", "accepted_revision": None})
        self.assertEqual(result["status"], "UNSUPPORTED")
        self.assertEqual(result["native_calls"], 0)
        self.assertNotEqual(result.get("executed_backend"), "synthetic/1")

    def test_contiguous_typed_exchange_and_validated_file_references(self):
        result = self.call("exchange", {"values": [1, 2, 3, 4], "dtype": "f8", "shape": [2, 2]})
        self.assertEqual(result["in_process"]["transport"], "contiguous_typed_array")
        self.assertEqual(result["cross_process"]["transport"], "validated_file_reference")
        self.assertEqual(result["array_json_copies"], 0)
        self.assertEqual(result["cross_process"]["bytes"], 32)


def dependency_test(edit):
    def test(self):
        result = self.call("replay_edit", {"case": fixture("synthetic.json"), "edit": edit,
                                           "mode": "incremental", "backend": "synthetic/1"})
        facts = fixture("dependency_facts.json")[edit]
        self.assertEqual(sorted(result["actual_reuse"]["retained"]), sorted(facts["retained"]))
        self.assertEqual(sorted(result["actual_reuse"]["rebuilt"]), sorted(facts["rebuilt"]))
        for item in result["reuse_provenance"]:
            self.assertTrue(item["dependency_identity"])
            self.assertTrue(item["observed_object_identity"])
            self.assertNotEqual(item["source"], "planned_only")
        self.assertGreater(len(result["reuse_provenance"]), 0)
        self.assertLessEqual(result["native_calls"], 1)
    return test


for _edit in ("initial", "power", "source_move", "cooling", "copper", "axes", "joint"):
    setattr(Replay, f"test_actual_dependency_reuse_{_edit}", dependency_test(_edit))


def reconstruction_test(representation):
    def test(self):
        result = self.call("compare_reconstruction", {"representation": representation,
                           "backend": "synthetic/1", "case": fixture("synthetic.json"),
                           "modes": ["cold", "rebuild", "incremental"]})
        runs = result["runs"]
        self.assertEqual([r["mode"] for r in runs], ["cold", "rebuild", "incremental"])
        self.assertNotEqual(runs[0]["process_id"], runs[1]["process_id"])
        self.assertEqual(runs[1]["process_id"], runs[2]["process_id"])
        self.assertTrue(runs[0]["independently_reconstructed"])
        self.assertTrue(runs[1]["forced_rebuild"])
        for run in runs:
            self.assertEqual(run["controls"], runs[0]["controls"])
            self.assertEqual(run["discretization"], runs[0]["discretization"])
            self.physical_pass(run)
            self.cost(run)
            self.assertLessEqual(run["max_difference_from_rebuild_K"], 1e-5)
            self.assertEqual(len(run["temperature_K"]), len(runs[0]["temperature_K"]))
            self.assertLessEqual(max(abs(a-b) for a, b in zip(run["temperature_K"], runs[0]["temperature_K"])), 1e-5)
    return test


for _representation in ("scalar", "diag3"):
    setattr(Replay, f"test_incremental_same_discretization_{_representation}", reconstruction_test(_representation))


def file_test(kind):
    def test(self):
        path = self.output / "array.bin"
        path.write_bytes(b"\0" * 8)
        reference = {"path": "array.bin", "bytes": 8, "dtype": "f8", "shape": [1],
                     "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
        if kind == "escape":
            reference["path"] = "../array.bin"
        elif kind == "absolute":
            reference["path"] = str(path.resolve())
        elif kind == "tampered":
            path.write_bytes(b"\1" * 8)
        elif kind == "length":
            reference["shape"] = [2]
        elif kind == "symlink":
            (self.output / "alias.bin").symlink_to(path)
            reference["path"] = "alias.bin"
        self.require_rejection("validate_file_reference", reference)
    return test


for _kind in ("escape", "absolute", "tampered", "length", "symlink"):
    setattr(Replay, f"test_reject_file_reference_{_kind}", file_test(_kind))
