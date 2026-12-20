"""Synthetic vectors only; expected values never use the component under test."""
import copy
import math


def vectors():
    cases = []

    def add(name, api, request, expected):
        cases.append(dict(name=name, api=api, request=copy.deepcopy(request), expected=copy.deepcopy(expected)))

    base = dict(schema="chipcae.screen-case/1", footprint_um=[4, 4],
                materials=[dict(material_id="M", k_W_mK=2)],
                layers=[dict(layer_id="L", thickness_um=1, material_id="M")],
                dies=[dict(die_id="D", layer_id="L", material_id="M",
                           rect_um=[0, 0, 2, 2], power_W=0, spots=[])],
                boundary=dict(ambient_C=35, bottom_C=35, top_W_m2K=5000,
                              stress_free_C=25, sides="adiabatic", contact="none"),
                metrics=["die_peak", "hotspot"])
    add("zero_power_empty_spots_preserve_geometry", "validate_case", base,
        dict(status="VALID", die_count=1, layer_count=1))
    for field in ("materials", "layers", "dies"):
        bad = copy.deepcopy(base)
        bad[field] = []
        add("reject_empty_" + field, "validate_case", bad, dict(status="REJECTED"))
    for label, path, value in [
        ("schema", ["schema"], "chipcae.screen-case/9"),
        ("enum_case", ["boundary", "sides"], "Adiabatic"),
        ("missing_layer", ["dies", 0, "layer_id"], "absent"),
        ("missing_material", ["layers", 0, "material_id"], "absent"),
        ("negative_volume", ["layers", 0, "thickness_um"], -1),
        ("nan", ["dies", 0, "power_W"], "NaN"),
        ("infinity", ["dies", 0, "power_W"], "Infinity"),
    ]:
        bad = copy.deepcopy(base)
        node = bad
        for key in path[:-1]:
            node = node[key]
        node[path[-1]] = value
        add("reject_" + label, "validate_case", bad, dict(status="REJECTED"))
    bad = copy.deepcopy(base)
    bad['dies'].append(copy.deepcopy(bad['dies'][0]))
    add("duplicate_identity", "validate_case", bad, dict(status="REJECTED"))
    bad['dies'][1]['die_id'] = 'd'
    add("case_sensitive_identity", "validate_case", bad, dict(status="VALID", die_count=2))
    add("duplicate_json_key", "validate_case", {"raw_json": '{"schema":1,"schema":2}'}, dict(status="REJECTED"))
    for ids in ([1, 1], [10, 2]):
        add("block_order_" + str(ids), "validate_case", dict(case=base, block_ids=ids), dict(status="REJECTED"))
    add("count_overflow", "validate_case", dict(case=base, shape=[2**63, 4, 4]), dict(status="REJECTED"))
    add("empty_refinement", "validate_case", dict(case=base, selection=[]), dict(status="VALID", die_count=1))
    for domain, same, want in [("identity", True, "IDEMPOTENT"), ("identity", False, "CONFLICT"),
                               ("request", True, "IDEMPOTENT"), ("request", False, "CONFLICT"),
                               ("logical_file", True, "IDEMPOTENT"), ("logical_file", False, "CONFLICT")]:
        add(f"duplicate_{domain}_{same}", "validate_case", dict(domain=domain, first=base,
            second=base if same else dict(base, footprint_um=[8, 4])), dict(status=want))
    # All 24 indices, hand-written expected permutation for nx=2, ny=3, nz=4.
    forward = [0,1,2,3,12,13,14,15,4,5,6,7,16,17,18,19,8,9,10,11,20,21,22,23]
    add("non_square_forward", "permute", dict(shape=[2,3,4], values=list(range(24)), direction="prototype_to_v3"), dict(values=forward))
    add("non_square_inverse", "permute", dict(shape=[2,3,4], values=forward, direction="v3_to_prototype"), dict(values=list(range(24))))
    add("f8_bitwise_including_signed_zero", "roundtrip", dict(bits=["0000000000000000", "8000000000000000", "0000000000000001", "3ff0000000000000", "7fefffffffffffff"]), dict(bits=["0000000000000000", "8000000000000000", "0000000000000001", "3ff0000000000000", "7fefffffffffffff"]))
    for bits in ("7ff0000000000000", "fff0000000000000", "7ff8000000000000"):
        add("nonfinite_bits_"+bits, "roundtrip", dict(bits=[bits]), dict(status="REJECTED"))
    add("rfc8785_fixed_vector", "canonicalize", dict(raw_json='{"z":-0.0,"a":1e-7,"n":1e20}'), dict(canonical='{"a":1e-7,"n":100000000000000000000,"z":0}'))
    for kind, equal in [("unordered_materials", True), ("layer_order", False), ("connection_order", False), ("physical_content", False), ("raw_whitespace", False)]:
        add("digest_"+kind, "canonicalize", dict(mutation=kind, case=base), dict(equal=equal, version="screen-c14n/1"))
    for check, t, equal in [("original_relative",3e-10,True), ("max_cell_abs",1e-8,False), ("global_abs",1e-9,False), ("adiabatic_abs",1e-9,False), ("copper_volume_relative",1e-12,True)]:
        for label, v, passed in [("below",math.nextafter(t,0),True), ("equal",t,equal), ("above",math.nextafter(t,math.inf),False)]:
            for sign in (-1,1):
                add(f"{check}_{label}_{sign}", "compare_pair", dict(check=check, value=sign*v, unit="W" if check.endswith("abs") else "1", display_digits=2), dict(status="PASS" if passed else "FAIL"))
    add("opposite_sides_cannot_cancel", "compare_pair", dict(check="adiabatic_sides", values=dict(xmin=2e-9,xmax=-2e-9,ymin=0,ymax=0)), dict(status="FAIL"))
    add("missing_side", "compare_pair", dict(check="adiabatic_sides", values=dict(xmin=0,xmax=0,ymin=0)), dict(status="UNVERIFIED"))
    for mutation in ("direction_reversed", "gap_as_copper_bridge", "via_false_through", "via_missing_contact", "via_double_count", "negative_eigenvalue", "wiener_below", "wiener_above", "rhs_stale", "recovery_map_changed"):
        add(mutation, "compare_pair", dict(synthetic_mutation=mutation, product_pass=True, resealed=True), dict(status="FAIL", eligible=False))
    for angle in (-45,45):
        add(f"diag3_{angle}", "compare_pair", dict(representation="diag3", angle_deg=angle), dict(status="UNVERIFIED", directionality="unexpressed", eligible=False))
    for missing in ("tolerance_signature", "reference_stability", "minimum_resolvable_change", "window_rule", "zero_denominator_rule"):
        add("missing_"+missing, "compare_pair", dict(missing=[missing], difference=0), dict(status="UNVERIFIED", eligible=False))
    for mutation in ("missing", "wrong_method", "digest_drift", "missing_pm_signature", "missing_vv_signature", "post_result_tolerance", "empty_checks", "duplicate_checks"):
        add("lock_"+mutation, "load_locks", dict(synthetic_mutation=mutation), dict(dispatch=False, eligible=False))
    for geometry in ("horizontal", "vertical", "plus45", "minus45", "gap", "island", "via_layers", "pad_contact"):
        for gradient in ("X", "Y"):
            add(f"reference_{geometry}_{gradient}", "solve_reference", dict(synthetic_geometry=geometry, gradient=gradient, copper_volume=1, refinements=[1,2,4], windows=[8,16], authorized=True), dict(level_count=3, window_count=2, metrics=["resistance", "signed_transverse_flux", "local_drop", "peak_temperature", "peak_position", "original_position_temperature"], stability="UNVERIFIED", window_status="UNVERIFIED"))
    for name, request, expected in [
        ("uniform_plate", dict(length=2,area=1,k=2,power=4), dict(resistance=1,temperature_drop=4)),
        ("series_layers", dict(lengths=[1,2],conductivities=[1,2],area=1,power=2), dict(resistance=2,temperature_drop=4)),
        ("parallel_network", dict(conductances=[1,3],power=8), dict(resistance=0.25,temperature_drop=2)),
    ]:
        add(name, "solve_reference", dict(analytic=name, **request), dict(**expected, numeric_status="UNVERIFIED"))
    for experiment in ("fixed_grid_change_representation", "fixed_representation_change_grid", "joint"):
        for path in ("move_source_then_copper", "copper_then_move_source"):
            add(experiment+"_"+path, "score_suite", dict(experiment=experiment, edit_path=path, compare="incremental_vs_full", same_representation=True, same_discretization=True), dict(paired=True, layers=["mapping","discretization","equivalence"], eligible=False))
    for mismatch in ("representation", "discretization", "missing_edit_path", "missing_control"):
        add("unpaired_"+mismatch, "score_suite", dict(mismatch=mismatch), dict(comparison_performed=False, status="UNVERIFIED"))
    add("group5_paused_group6_missing", "score_suite", dict(groups=[1,2,3,4,5,6], real_input=None), dict(group5=dict(status="PAUSED", in_thermal_denominator=False), group6=dict(status="UNVERIFIED", missing=[dict(item="real_input", owner="data_provider")]), eligible=False, exit_code=2))
    add("known_fail_beats_missing", "score_suite", dict(known_failure=True, missing=["signature"]), dict(status="FAIL",exit_code=1,eligible=False))
    add("conflict_retains_both_sources", "score_suite", dict(conflict=dict(clause="synthetic:1", code="synthetic.py:2")), dict(status="CONFLICT",sources=["synthetic:1","synthetic.py:2"],eligible=False))
    add("no_automatic_reference", "score_suite", dict(reference=None, authorization=False), dict(reference_jobs_started=0,status="UNVERIFIED",eligible=False))
    return cases
