# Production STEP assembly export

Build this leaf with `CHIPCAE_ENABLE_OCCT=ON`. `chipcae_assembly_export`
uses `geometry::import_step`, its original SI topology and its body enumeration.
It preserves diagnostics and refuses tier B/C defects, unbound bodies, duplicate
paths/roles, noncuboid volume, overlapping solids and unsupported face contacts.
The JSON output follows `chipcae.rb1-assembly/1`; the separate evidence file
records every unordered body pair, zero-based OCCT face ordinals and measured
common areas, including separated pairs. No source data belongs in this directory.

```
chipcae_assembly_export config.json assembly.json face-evidence.json
chipcae_assembly_export --measure config.json face-evidence.json
```

Both commands read back written JSON. The first hashes the actual mapped file,
source STEP, board, material map and formal native evidence and refuses changes
during export. Native source kind and original/material/mapped SHA must agree. The second
produces only `MEASURED_UNBOUND_NOT_SOLVER_INPUT` evidence: it does not create a
solver assembly or accept a missing mapping as a successful formal export.
After the formal board importer succeeds, rerun the first command with its actual
mapped file; never substitute a synthetic mapping or invent a hash.

Configuration fields (unknown/duplicate keys are rejected): `source_step`,
`source_board`, `source_materials` (material map), `mapped_problem`, `native_evidence` are paths
relative to the config; `material_library` names the original material library.
Its SHA and complete body-to-material bindings are recorded in the evidence;
conductivities must agree with that library, including `air_opening_reg`.
`placement_m` is an assumed translation; `scales_m`
is the production reader's `[L,t_min,h_xy,dbu_m]`; `lower_gap_m` explicitly
records the assumed board-to-silicon air path. `bindings` lists
`{id,role,step_body,material_ref,k_W_mK}` for every original body, using complete STEP paths.
Conductivities and placement are assumptions; source coordinates, volumes and
face areas are measured. The consumer independently checks the lower gap against
the mapped substrate and rejects obstructed or incompatible paths.

The measured 538 micrometre separation above adhesive elevation is distinct from
the board-to-silicon air thickness; the assembly card's first-run placement uses
558 micrometres above the substrate, including the 20 micrometre lower segment.
No silicon-to-adhesive contact is inferred from those vertical distances.

`ctest -R '^assembly_export_contract$'` runs C++ positive and negative geometry
and binding checks, plus generated STEP → production reader → JSON → disk readback
and missing-mapping/duplicate-key rejection. These generated boxes are unit tests,
not real-case evidence.

真实几何、假设工况，仅验证流程，不能认定实际温度。
