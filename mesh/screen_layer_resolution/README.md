# Layer resolution acceptance tests (RED phase)

This leaf contains synthetic acceptance tests and link-only `NOT_IMPLEMENTED`
stubs. It implements no mesh, solver, audit, validation or dispatch behavior.
The private `v1` interface is a test-first proposal; existing public interfaces
and the `cc_struct_tpfa/1` capability are unchanged.

Run with the normal queued tool names:

```sh
cmake -S mesh/screen_layer_resolution -B build/c1218-mesh-layer -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_WARNINGS_AS_ERRORS=ON
cmake --build build/c1218-mesh-layer -j2
ctest --test-dir build/c1218-mesh-layer --output-on-failure --no-tests=error -R '^screen_mesh_layer$'
```

The aggregate executes 149 named vectors, catches each assertion separately,
returns nonzero on any failure, and writes `screen_mesh_layer.results.txt` into
the CTest working directory. There are no skip paths or expected-failure CTest
properties. Empty or incomplete execution is an error. Both standalone use and
`add_subdirectory` are supported; the parent must enable testing for CTest discovery.

`fixtures/generate.py` uses Python's exact rational arithmetic and exhaustive
rectangle intersection, independently of the proposed production sweep. Committed
`vectors.hpp` is the oracle; tests never regenerate it from candidate outputs.
The ratios 1/2/4 have exactly 1/4/16 subfaces. The remainder oracle has widths
3/8, 1/8, 1/4, 1/4 and explicit cell pairs. Binary coordinates, areas and centroids
have exact representable expectations. Non-square adapter vectors transcribe the
synthetic handoff `non-square-index.json` (2x3x4), including the two different
legacy orders. The new layer-local order is j*nx+i and is not the frozen 3D order.

`tests/reference.cpp` contains only independent test fixtures and analytic
formulas. Four-layer thermal thicknesses are .02/.18/.45/.35 m (also a 1e-9 m
first layer), with kz .4/1.2/40/.25 W/(m K), bottom 300 K, ambient 306 K,
and top h=3 W/(m² K), following the analytic construction in struct thermal
32c09f2b tests/test_thermal.cpp:136–169. The test uses layer offsets, not the
reference solver's z-fast indexing. Per-cell maximum temperature error is
inclusive <=1e-6 K. Half-cell powers are recomputed independently on each side
of a common recovered temperature; their sum must be strictly <1e-8 W.
The hand-derived audit fixture uses T=300+z and kz=2, a single coarse cell
and four fine cells; bottom outward power is +2 W and top is -2 W.

Manufactured slanted and eccentric fields record every cell temperature,
subface flux, position, absolute and nonzero-reference relative differences,
and peak cell, with separate UNVERIFIED records. The eccentric polynomial is
T=300+z+x²(1-x)y(1-y)z(2-z), k=1. Its prescribed source is -Laplacian(T);
source sampling is at each cell center. These are diagnostic manufactured
vectors, not a certified local reference or a local accuracy gate. There is
no invented tolerance for these fields, coarse-face sums, or generic floats.

Criterion provenance: N0 v3.2 checker-lock §2 (cell <1e-8 W, global and each
adiabatic side <1e-9 W), §4 (layered <=1e-6 K); struct thermal 32c09f2b
src/audit.cpp:90–100 and tests/test_thermal.cpp:53 (jump <1e-8 W).
Boundary vectors cover each sign and immediately adjacent f8 values. NaN and
infinity always fail. Mutations include omitted/duplicated/misaddressed faces,
wrong material and half-cell conductivity, mirrored powers, wrong common face
temperature, source cancellation, and opposite boundary flux cancellation.

Missing method signatures/locks must reject dispatch as UNSUPPORTED. Missing
coarse/local criteria must retain provenance and reason as UNVERIFIED. Known
violations must be FAIL even when unsigned criteria coexist. `eligible=false`
is required throughout. Synthetic success cannot certify screen_sources or
publish an executable capability. No HMM thresholds are borrowed.

Leaf wall time and getrusage raw high-water RSS are reported with platform,
original unit and conversion to B (Linux KiB; Apple B). Fixture sizes/bytes are
explicitly labeled fixture data. Candidate stage counts and exchange sizes are
UNVERIFIED until the missing operations run. These metrics cannot establish the
million-cell complete-process resource gate. Failures and elapsed costs remain
in the log. No real board or private challenge data is included.
