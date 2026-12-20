This is a TEST-FIRST acceptance leaf, not an executable screening capability.
The only component symbol, internal `screen_diag3::v1::evaluate`, is a deliberately
empty stub. Replace it with the component's behavior in the implementation pass.
No existing production entry point is changed.

The test adapter transports small synthetic requests, not production arrays.
`op` selects wiener/validate/resolve/mapping/provenance and related checks; these
are test seam operations, not additions to I25. Material lookup passes the real
MaterialParams objects. Nonfinite test tokens NaN/Infinity/-Infinity represent
nonfinite values at this internal seam; they are not accepted JSON numbers.
The future implementation must reject them before arithmetic.

aggregate.py generates deterministic positive/negative vectors with stable IDs,
counts every execution, catches per-case failures and never treats skips as success.
Fraction supplies the independent Wiener oracle; integer prism intersections supply
mapping references. Exact boundary tests have no epsilon. Provenance pair tests
require actual before/after binding values, as well as dependency invalidation.
No real board or proprietary specification is included.

Configure with CMAKE_BUILD_TYPE=Release, CHIPCAE_BUILD_TESTS=ON, and
CMAKE_PREFIX_PATH pointing at Kokkos. CHIPCAE_REPOSITORY_ROOT can point at repository
headers. Missing Kokkos, MaterialParams, jsoncons or Python fails configuration.
The leaf also supports add_subdirectory from a parent that calls enable_testing().
CTest name: screen_material_diag3; labels: screen;material;tierA;numerical;
timeout: 120 seconds. Werror is always enabled for the acceptance targets.

UNVERIFIED assertions exercise missing reference/tolerance/zero-rule ownership;
these are not quantitative engineering acceptance. All screening eligibility
remains false. Resource and performance certification of the complete process,
real product wiring, signed checker locks and real-board references remain outside
this synthetic red pass. No performance claim is made for the empty stub.
