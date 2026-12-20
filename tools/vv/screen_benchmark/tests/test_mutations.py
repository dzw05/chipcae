# SPDX-License-Identifier: Apache-2.0
"""Known-broken copies are built from independent input facts, never SUT output.

The unimplemented checker must not pass these tests merely by rejecting everything:
first require a valid control, then require the specific broken-copy diagnostic.
"""
import copy
import json
from support import Acceptance, fixture

MUTATIONS = {
    "stale_rhs": ("rhs_W", [0, 1], "rhs_mismatch"),
    "stale_K": ("operator", [[3, -1], [-1, 2]], "operator_mismatch"),
    "swapped_indexing": ("indexing", [1, 0], "indexing_mismatch"),
    "wrong_units": ("unit", "mW", "unit_mismatch"),
    "mirrored_flux": ("face_outward_W", [[1, 1]], "face_orientation"),
    "missing_die": ("dies", ["Die-a"], "missing_die"),
    "tampered_evidence": ("binding", {"case_id": "other", "operator_id": "op-a", "request_id": "req-a"}, "binding_mismatch"),
    "invented_reuse": ("actual_reuse", {"retained": ["M", "L", "K", "b", "recovery"], "rebuilt": []}, "reuse_mismatch"),
    "extra_native_solve": ("native_calls", 2, "native_call_budget"),
    "wrong_method": ("method", "cc_struct_tpfa/1", "method_mismatch"),
}


class Mutations(Acceptance):
    def test_valid_synthetic_control_retains_missing_engineering_evidence(self):
        result = self.call("validate_evidence", {"case": fixture("evidence_problem.json"),
                                               "evidence": fixture("valid_evidence.json")})
        self.assertEqual(result["harness_status"], "PASS")
        self.assertEqual(result["engineering_status"], "UNVERIFIED")
        self.assertFalse(result["formal_product_acceptance"])
        self.assertTrue(result["missing"])

    def test_duplicate_evidence_keys_rejected_before_parsing_can_hide_them(self):
        control = self.call("parse_evidence", {"raw_utf8": json.dumps(fixture("valid_evidence.json"))})
        self.assertEqual(control["harness_status"], "PASS")
        raw = json.dumps(fixture("valid_evidence.json"))
        raw = raw[:-1] + ', "native_calls": 2}'
        result = self.call("parse_evidence", {"raw_utf8": raw})
        self.assertEqual(result["status"], "REJECTED")
        self.assertIn("duplicate_key", result["diagnostics"])

    def test_empty_aggregate_or_missing_branch_never_passes(self):
        for counts in ({}, {"generation": 1, "replay": 0, "checks": 1, "mutations": 1}):
            with self.subTest(counts=counts):
                result = self.call("aggregate_status", {"executed_counts": counts, "missing_branches": ["local_source"]})
                self.assertEqual(result["status"], "FAIL")


def mutation_test(name):
    def test(self):
        control = fixture("valid_evidence.json")
        payload = {"case": fixture("evidence_problem.json"), "evidence": control}
        valid = self.call("validate_evidence", payload)
        self.assertEqual(valid["harness_status"], "PASS", "Checker must accept valid control first")
        key, value, diagnostic = MUTATIONS[name]
        broken = copy.deepcopy(control)
        broken[key] = value
        payload["evidence"] = broken
        result = self.call("validate_evidence", payload)
        self.assertEqual(result["harness_status"], "FAIL")
        self.assertIn(diagnostic, result["diagnostics"])
    return test


for _name in MUTATIONS:
    setattr(Mutations, f"test_detect_{_name}", mutation_test(_name))
