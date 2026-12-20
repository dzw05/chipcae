"""Generate only deterministic synthetic coverage inventory, never adapter goldens."""
from pathlib import Path

cases = """A1.layers A2.thickness A2.material A2.number A3.permutation A3.missing
A3.endpoint A4.units A4.solid A4.window A4.union A4.openings_missing A5.M2
A5.id_string A5.id_zero A5.id_unsafe A5.id_duplicate A5.id_order A5.overlap
E.null E.recovery_null E.layout_null_copper E.layout_null_allowed E.digest E.dependency
E.duplicate E.roundtrip B.empty B.duplicate_layer B.order_missing B.order_duplicate
B.source_missing B.source_duplicate B.source_seal B.material_unresolved
B.material_duplicate B.case_endpoint B.enum B.tensor_enum B.tensor_nan
B.geometry_overflow B.geometry_zero B.geometry_unsupported B.volume_overflow
B.block_negative B.block_zero B.zero_power_empty B.utf8_case B.via_provenance
B.via_duplicate B.via_span E.checklists E.known_failure B.map_diagnostic""".split()
cases += [f"A4.count.{n}" for n in (1, 2, 10, 11)]
cases += [f"A4.thickness.{n}" for n in (0, 39, 41, 79, 81)]
cases += [f"A4.adjacent.{n}.{s}" for n in (40, 80) for s in (-1, 1)]
cases += [f"A5.oracle.{s}" for s in ("row_source", "merge", "wrong_die", "drop", "duplicate")]
cases += [f"E.remove.{s}" for s in ("layout", "equivalent", "projection", "recovery", "applicability", "risks")]
cases += [f"B.{field}.{s}" for field in ("thickness", "dbu") for s in ("nan", "inf", "negative")]
cases += [f"E.record_missing.{s}" for s in ("version", "source", "sha256")]
cases += ["E.empty_risks_allowed", "E.binary64", "B.map_duplicate"]
cases += ["X.via_permutation", "X.die_overlap", "X.axis_order", "X.axis_boundary"]
cases += [f"X.archive.{s}" for s in ("truncated", "checksum", "trailing", "version")]
cases += ["R1.no_dies", "R4.nested_union", "R4.real_boundary", "R5.mask_window", "R6.same_material_origins"]
cases += [f"R2.archive.{s}" for s in ("records", "flat_z", "negative_thickness", "flat_axis", "missing_risks", "missing_die")]
cases += [f"R3.volume.{s}" for s in ("zero", "missed_window", "wrong_unit")]
assert len(cases) == len(set(cases))
Path(__file__).with_name("coverage-manifest.txt").write_text("\n".join(sorted(cases)) + "\n")
