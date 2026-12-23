RB1 minimal interface (SI units)

`Problem::boundaries` has exactly six entries, in -x,+x,-y,+y,-z,+z order.
Each is `Boundary{BoundaryKind::adiabatic,0,0}`, `Boundary{BoundaryKind::fixed,T,0}`,
or `Boundary{BoundaryKind::convective,T_inf,h}`. Undeclared entries fail.
An empty vector is reserved for legacy volume-source callers using bottom_K,
ambient_K and h. Surface-source callers must explicitly declare all six faces.
All-adiabatic inputs fail before factorization: with sources they are incompatible;
without sources they are singular. Temperatures remain rises above bottom_K.

`SurfaceSource{lo,hi,P}` requires lo.z=hi.z on a grid face below the top of the
domain. Power is distributed by xy intersection area to the single adjacent
cell layer above the plane. The equivalent volume source spans exactly that
layer. It enters source_W and RHS once; audit/intersection records reuse the
same conversion. Duplicate rectangle declarations fail; distinct sources add.
Loads are volume sources followed by converted surface sources, in input order.
This finite-volume convention locates discrete power at cell centers; no
additional face flux is added to the RHS or the exterior flux receipt.

`assembly_problem(problem,json)` consumes an array, for example:

```json
[{"name":"HOST_SILICON_BULK","lo":[0,0,0],"hi":[0.01,0.01,0.001],"material_id":1}]
```

Names must be unique, material IDs refer to the supplied material table. A box
covers cell centers in its half-open bounds. Later boxes override earlier ones;
uncovered cells retain their original IDs. Errors leave the input unchanged.
This is a raster adapter, not a STEP importer or proof of physical contact.

`write_field(stream,problem,result)` emits CSV with cv_id, i/j/k, xyz centers in
meters, absolute Kelvin and signed outward side fluxes. `write_audit_json` emits
nested [nx][ny][nz] arrays, axes in meters, material IDs/conductivities, sources,
explicit boundaries, hotspot receipt and six side heat flows. Its profile is
explicitly synthetic. A real RB1 driver must supply actual assembly evidence,
material_names and rb1_first_run profile to the independent verifier, together
with the authority records. The writer does not certify those external facts.

Tests cover all three operators, all six boundary orientations with block
partitioning and coarsening, the 1D solution and 30 W conservation, missing
boundaries, duplicate sources, doubled-power negative control, singular inputs,
and box material assignment. Solver acceptance thresholds are unchanged.

Direct `detail::audit` calls require six explicit boundary declarations; other sizes return an error.
`write_audit_json` sets the output stream failbit for mismatched grid/result sizes.

The native trace CLI now publishes `mapped_problem.txt` (geometry and materials only)
with its SHA-256 in `evidence.json`. `read_mapped_file` opens and validates this
versioned text exchange in native `(i*ny+j)*nz+k` order. No conditions are inferred.

`struct_thermal_mapped mapped_problem.txt conditions.json OUTPUT_DIR` reads the
file in a separate process, records its digest in `thermal.json`, applies explicit
six-face conditions and nonempty surface sources, and writes `temperature.csv`.
The conditions schema is `chipcae.thermal-conditions/1`; the checked-in synthetic
example is under `mesh/background/screen_real_trace/fixtures/mapped/conditions.json`.
Duplicate/unknown keys, missing faces, empty sources and unknown profiles reject.
The entry checks original-equation residual <=1e-12 and relative power balance
<=1e-12 (absolute floor 1 W). CSV/JSON disk readback is covered by a C++/CTest
pipeline through the formal IPC reader, `to_stack`, real via contacts and mapper.

This entry currently accepts only the explicitly synthetic profile. A PCB-only
mapping cannot establish the STEP silicon/TIM/lid assembly or its contacts. The
real first-run profile remains rejected until the production assembly bridge is
available; renaming a synthetic profile is not a real-board validation. CSV and
audit JSON are not desktop VTKHDF products and do not establish desktop readback.
