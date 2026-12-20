# SPDX-License-Identifier: Apache-2.0
import math
from fractions import Fraction
from support import Acceptance, fixture


class Checks(Acceptance):
    def test_opposite_lateral_violations_fail_despite_cancellation(self):
        result = self.call("check_balance", {"cell_W": [0], "global_W": 0,
                           "lateral_W": {"xmin": 2e-9, "xmax": -2e-9, "ymin": 0, "ymax": 0}})
        self.assertEqual(result["status"], "FAIL")
        self.assertEqual(set(result["failed_components"]), {"xmin", "xmax"})

    def test_zero_rhs_uses_native_zero_branch_without_artificial_denominator(self):
        result = self.call("check_native", {"rhs": [0, 0], "x": [0, 0], "residual": [0, 0],
                                           "native_exit": "zero_rhs", "rtol": 1e-12})
        self.assertEqual(result["status"], "PASS")
        self.assertEqual(result["branch"], "zero_rhs")
        self.assertIsNone(result["relative_denominator"])
        bad = self.call("check_native", {"rhs": [0, 0], "x": [1, 0], "residual": [0, 0],
                                        "native_exit": "zero_rhs", "rtol": 1e-12})
        self.assertEqual(bad["status"], "FAIL")

    def test_native_exit_and_stricter_tolerance_are_both_required(self):
        for native_exit, residual in (("iteration_limit", 1e-13), ("converged", 2e-12)):
            with self.subTest(native_exit=native_exit):
                result = self.call("check_native", {"rhs": [1], "x": [1], "residual": [residual],
                                                   "native_exit": native_exit, "rtol": 1e-12})
                self.assertEqual(result["status"], "FAIL")

    def test_layered_1d_independent_thermal_resistance(self):
        facts = fixture("thermal_facts.json")["layered_1d"]
        result = self.call("thermal_reference", {"kind": "layered_1d", "parameters": facts})
        self.assertEqual(len(result["face_K"]), 3)
        self.assertEqual(len(result["center_K"]), 2)
        for got, expected in zip(result["face_K"], [300, 301, 302]):
            self.assertLessEqual(abs(got-expected), 1e-6)
        for got, expected in zip(result["center_K"], [300.5, 301.5]):
            self.assertLessEqual(abs(got-expected), 1e-6)
        self.cost(result)

    def test_same_grid_independent_rational_reference(self):
        facts = fixture("thermal_facts.json")["same_grid"]
        result = self.call("thermal_reference", {"kind": "same_grid", "parameters": facts})
        self.assertEqual(len(result["temperature_K"]), 2)
        expected = [float(Fraction(2, 3)), float(Fraction(1, 3))]
        for actual, want in zip(result["temperature_K"], expected):
            self.assertLessEqual(abs(actual-want), 1e-5)
        self.assertTrue(result["independent_reference"])
        self.assertGreater(result["reference_precision_bits"], 53)
        self.cost(result)

    def test_diag3_affine_checks_each_face_flux(self):
        facts = fixture("thermal_facts.json")["diag3"]
        result = self.call("thermal_reference", {"kind": "diag3_affine", "parameters": facts})
        self.assertEqual(len(result["positive_face_W"]), 3)
        for actual, want in zip(result["positive_face_W"], [-2, -6, -12]):
            self.assertLessEqual(abs((actual-want)/want), 1e-9)
        self.cost(result)

    def test_mms_three_consecutive_refinements_and_observed_order(self):
        result = self.call("thermal_reference", {"kind": "mms", "levels": [8, 16, 32, 64],
                           "nonuniform_axes": True, "variable_coefficients": True,
                           "tensor": "diag3", "independent_authorization": "synthetic-reference"})
        self.assertGreaterEqual(len(result["levels"]), 3)
        errors, h = result["temperature_L2"], result["h"]
        self.assertEqual(len(errors), len(result["levels"]))
        self.assertEqual(len(h), len(errors))
        for i in range(len(errors)-1):
            self.assertGreater(errors[i+1], 0)
            self.assertGreater(h[i], h[i+1])
            self.assertGreaterEqual(math.log(errors[i]/errors[i+1])/math.log(h[i]/h[i+1]), 1.8)
        self.cost(result)

    def test_local_source_full_die_search_and_probes(self):
        result = self.call("local_source", {"case": fixture("synthetic.json"),
                           "inspect": ["full_die", "old_probe", "new_hotspot", "unpowered_neighbour", "spot_exterior"]})
        self.assertEqual(set(result["dies"]), {"Die-a", "die-a"})
        self.assertEqual(result["dies"]["die-a"]["power_W"], 0)
        for die in result["dies"].values():
            field = die["full_field_K"]
            self.assertGreater(len(field), 0)
            self.assertLessEqual(abs(die["peak_K"]-max(field)), 1e-10)
            self.assertTrue(die["read_method"])
            self.assertGreater(die["support_volume_m3"], 0)
        self.assertEqual(set(result["inspected"]), {"full_die", "old_probe", "new_hotspot", "unpowered_neighbour", "spot_exterior"})
        self.assertGreater(len(result["spot_exterior_support"]), 0)
        self.assertTrue(result["old_probe"]["same_material_side"])

    def test_peak_movement_across_cell_triggers_risk_without_solve(self):
        result = self.call("resolution_risk", {"peak_delta_K": 0, "old_cell": [0, 0, 0], "new_cell": [1, 0, 0]})
        self.assertTrue(result["resolution_risk"])
        self.assertEqual(result["additional_native_calls"], 0)

    def test_zero_copper_must_be_exactly_zero(self):
        for measured, expected in ((0, "PASS"), (math.ulp(0.0), "FAIL")):
            with self.subTest(measured=measured):
                result = self.call("check_copper", {"reference_volume_m3": [0], "actual_volume_m3": [measured]})
                self.assertEqual(result["status"], expected)

    def test_tensor_positive_eigenvalues_and_wiener_bounds(self):
        # Equal fractions k=1,9: harmonic bound 1.8, arithmetic bound 5.
        for tensor, expected in (([2, 3, 4], "PASS"), ([0, 3, 4], "FAIL"),
                                 ([-1, 3, 4], "FAIL"), ([1, 3, 4], "FAIL"), ([6, 3, 4], "FAIL")):
            with self.subTest(tensor=tensor):
                result = self.call("check_tensor", {"fractions": [0.5, 0.5], "conductivity": [1, 9], "diag": tensor})
                self.assertEqual(result["status"], expected)

    def test_false_and_duplicate_via_connections_fail(self):
        for connections in ([{"id": "v", "start": "bottom", "end": "absent"}],
                            [{"id": "v", "start": "bottom", "end": "top"}] * 2):
            with self.subTest(connections=connections):
                case = fixture("synthetic.json")
                case["connections"] = connections
                self.require_rejection("validate_case", case)

    def test_missing_tolerances_or_unstable_reference_prohibit_ranking(self):
        for missing, stable in ((["engineering_tolerances"], True), ([], False)):
            with self.subTest(missing=missing, stable=stable):
                result = self.call("engineering_assessment", {"missing": missing, "reference_stable": stable})
                self.assertEqual(result["status"], "UNVERIFIED")
                self.assertFalse(result["ranking_allowed"])
                self.assertFalse(result["elimination_allowed"])

    def test_auxiliary_tolerance_cannot_replace_physical_gate(self):
        result = self.call("compare_auxiliary", {"reference": 1, "actual": 1+5e-6,
                           "physical_imbalance_W": 1e-8})
        self.assertTrue(result["auxiliary_pass"])
        self.assertEqual(result["physical_status"], "FAIL")

    def test_report_costs_estimator_qualification_and_gaps(self):
        result = self.call("report", {"interactive_s": list(range(1, 21)),
                           "batch": {"candidates": 32, "wall_s": 8}, "qualification": None,
                           "whole_run_s": {"cold": 10, "incremental": 12},
                           "stage_s": {"mapping": 3, "interface": 1, "pc_setup": 3, "solve": 1,
                                       "recovery": 2, "output": 2},
                           "missing": ["signed_method_checker", "original_tolerances", "accepted_backend_revision"]})
        self.assertEqual(result["interactive"]["p95_estimator"], "nearest_rank")
        self.assertAlmostEqual(result["interactive"]["median_s"], 10.5, delta=1e-10)
        self.assertAlmostEqual(result["interactive"]["p95_s"], 19, delta=1e-10)
        self.assertAlmostEqual(result["interactive"]["max_s"], 20, delta=1e-10)
        self.assertAlmostEqual(result["batch"]["candidates_per_s"], 4, delta=1e-10)
        self.assertIsNone(result["batch"]["first_qualifying_time_s"])
        self.assertTrue(result["batch"]["qualification_missing_reason"])
        self.assertAlmostEqual(result["net_whole_run_savings_s"], -2, delta=1e-10)
        self.assertFalse(result["speedup_proven"])
        self.assertEqual(result["engineering_status"], "UNVERIFIED")
        self.assertFalse(result["formal_product_acceptance"])
        self.assertTrue(result["harness_status"])
        self.assertTrue(result["numerical_status"])
        self.assertTrue(result["measured_cost_status"])
        self.assertEqual({m["id"] for m in result["missing"]},
                         {"signed_method_checker", "original_tolerances", "accepted_backend_revision"})
        self.assertEqual(result["owners"]["engineering_tolerances"], "verification/product")
        self.assertEqual(result["owners"]["solver_evidence"], "solver")

    def test_cell_savings_alone_never_prove_speedup(self):
        result = self.call("report_savings", {"old_cells": 100000, "new_cells": 5000, "wall_s": None})
        self.assertFalse(result["speedup_proven"])
        self.assertEqual(result["performance_status"], "UNVERIFIED")

    def test_failures_and_recovery_remain_in_total_cost(self):
        result = self.call("report_attempts", {"attempts": [{"status": "FAIL", "wall_s": 5},
                                                            {"status": "PASS", "wall_s": 2}], "recovery_s": 3})
        self.assertAlmostEqual(result["total_wall_s"], 10, delta=1e-10)
        self.assertEqual(result["failed_attempts"], 1)


# Each neighbor/sign is an independent unittest: one bad gate cannot hide another.
def gate_test(check, value, expected):
    def test(self):
        result = self.call("check_threshold", {"check_id": check, "value": value})
        self.assertEqual(result["status"], expected)
    return test


for _check, _limit, _inclusive in (("original_relative", 3e-10, True), ("max_cell_abs", 1e-8, False),
                                 ("global_abs", 1e-9, False), ("adiabatic_abs", 1e-9, False),
                                 ("layered_error_K", 1e-6, True), ("same_grid_error_K", 1e-5, True),
                                 ("diag3_face_relative", 1e-9, True), ("copper_relative", 1e-12, True)):
    for _side, _value, _pass in (("below", math.nextafter(_limit, 0), True),
                                ("equal", _limit, _inclusive),
                                ("above", math.nextafter(_limit, math.inf), False)):
        for _sign in (1, -1):
            setattr(Checks, f"test_gate_{_check}_{_side}_{'positive' if _sign == 1 else 'negative'}",
                    gate_test(_check, _sign*_value, "PASS" if _pass else "FAIL"))
for _side, _value, _pass in (("below", math.nextafter(1.8, 0), False), ("equal", 1.8, True),
                            ("above", math.nextafter(1.8, math.inf), True)):
    setattr(Checks, f"test_gate_mms_order_{_side}", gate_test("mms_order", _value, "PASS" if _pass else "FAIL"))


def risk_test(value, expected):
    def test(self):
        result = self.call("resolution_risk", {"peak_delta_K": value, "old_cell": [0, 0, 0], "new_cell": [0, 0, 0]})
        self.assertEqual(result["resolution_risk"], expected)
        self.assertEqual(result["additional_native_calls"], 0)
    return test


for _side, _value, _risk in (("below", math.nextafter(0.1, 0), False), ("equal", 0.1, False),
                            ("above", math.nextafter(0.1, math.inf), True)):
    for _sign in (1, -1):
        setattr(Checks, f"test_resolution_{_side}_{_sign}", risk_test(_sign*_value, _risk))


def memory_test(value, expected):
    def test(self):
        result = self.call("memory_gate", {"cells": 1000000, "complete_lifetime_rss_bytes": value})
        self.assertEqual(result["status"], expected)
    return test


for _value, _expected in ((999999999, "PASS"), (1000000000, "PASS"), (1000000001, "FAIL")):
    setattr(Checks, f"test_million_cell_memory_{_value}", memory_test(_value, _expected))


def error_cost_test(kind):
    def test(self):
        result = self.call("thermal_experiment", {"kind": kind, "backend": "synthetic/1",
                           "reference_authorization": "independent-synthetic-reference"})
        self.assertGreater(result["executed_cases"], 0)
        self.assertGreater(len(result["errors"]), 0)
        for value in result["errors"].values():
            self.assertGreaterEqual(value, 0)
            self.assertTrue(math.isfinite(value))
        self.assertTrue(result["independent_reference"])
        self.cost(result)
        self.assertEqual(result["engineering_status"], "UNVERIFIED")
        self.assertFalse(result["cell_savings_prove_speedup"])
    return test


for _kind in ("interlayer_oblique_gradient", "layered_1d", "local_source", "local_refinement"):
    setattr(Checks, f"test_error_and_total_cost_{_kind}", error_cost_test(_kind))
