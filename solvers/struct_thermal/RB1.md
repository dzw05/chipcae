RB1 minimal interface (SI units)

An explicit `Problem::boundaries` vector has six entries in -x,+x,-y,+y,-z,+z order.
Each is `Boundary{BoundaryKind::adiabatic,0,0}`, `Boundary{BoundaryKind::fixed,T,0}`,
or `Boundary{BoundaryKind::convective,T_inf,h}`. Undeclared entries fail.
With any surface source, even alongside volume sources, all six faces must
be explicit. Neither the solver nor a direct `detail::audit` call accepts
an empty or partial vector in that case.

Only when `surface_sources` is empty may a legacy caller omit the entire
vector. This includes volume-only and zero-source problems. The defaults
are adiabatic on both x and y pairs, fixed at `bottom_K` on -z, and
convective with `ambient_K` and `h` on +z. A nonempty vector never
inherits missing faces.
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

Direct `detail::audit` calls validate six effective faces before computing
fluxes. For the legacy case above, the audit builds the defaults locally
without modifying the caller's problem. Otherwise it validates the supplied
vector as given. Invalid faces return a `boundary` error. The same heat
balance checks apply to both paths.
`write_audit_json` sets the output stream failbit for mismatched grid/result sizes.
