Internal `screen_diag3::v1` synthetic material checks

This leaf provides scalar/diag3 validation, real MaterialParams ID lookup,
strict Wiener comparisons, provenance binding, prism volume checks and a
contiguous-array Kokkos tensor checker. It changes no production entry point.
`evaluate` is a small-request acceptance seam; production arrays use
`check_tensors`, with Kokkos initialized by the caller.

Configure independently with CMAKE_BUILD_TYPE=Release, CHIPCAE_BUILD_TESTS=ON
and CMAKE_PREFIX_PATH pointing at Kokkos. CHIPCAE_REPOSITORY_ROOT selects the
existing MaterialParams/common headers. Kokkos, jsoncons, repository jobmgr SHA-256 and
Python are required. A parent may call enable_testing() and add_subdirectory().
CTest screen_material_diag3 has labels screen;material;tierA;numerical and a
120 second timeout. Its 205 deterministic vectors use Fraction bounds and
integer prism intersections as independent expectations. Assertions survive
Release. Nonfinite transport strings are deliberately invalid input.

Every physical bound uses the closed interval with no epsilon. Fraction sums
must equal one in deterministic extended host arithmetic; this choice is an
implementation policy pending the interface ruling, not an engineering tolerance.
Subnormal reciprocal overflow beyond binary64 is rejected. Original tensors
and bounds are retained. Device comparisons use contiguous arrays and no
floating point reduction, with explicitly copied small test transport inputs.

Provenance preserves full supplied evidence and ordered dependencies. Structure
bindings use SHA-256 through repository jobmgr over screen-c14n/1 domain-separated JSON,
shortest binary64 decimal spellings and UTF-16 member ordering. The M3 seam
constructs synthetic preview/command/model contexts; those hashes cannot be
substituted for complete product contexts. Source changes invalidate prior reuse;
this does not execute a new projection or recovery calculation.

Mapping checks integrate axis-aligned prisms and inspect positive-area prism
contacts. Reported via faults fail; actual ECAD via topology is not connected.
This representation does not integrate rotated polygons or prove supplier
coverage. Equivalent results remain UNVERIFIED. Directional requests explicitly
report that direction is unexpressed. Missing references/tolerances/zero rules
retain missing-item ownership (Zhiwei); dispatch is disabled, eligible=false.

The screen_diag3_bench executable measures the contiguous tensor comparison
for a requested cell count. It reports stage wall time, process peak RSS,
explicit host/device payload bytes and failure count. It excludes material
parsing, full solver state, production IPC, real-board geometry and signed
method checking. These figures cannot establish the full-process 1M/1GB gate.

Deviations from the implementation plan: related code is consolidated in
src/evaluate.cpp rather than four translation units. Existing aggregate.py is
retained unchanged as the deterministic vector generator and independent
oracle; no assertions were weakened. The executable is an internal synthetic
component, not a publishable screening capability. Product wiring, complete
rotated-layout integration, actual via proof, stable independent equivalence
references, signed tolerances and dual-signed checker locks remain outstanding.
