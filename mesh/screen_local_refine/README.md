Offline local refinement candidate, object version V1. `eligible` always stays false.

Configure this leaf with CMAKE_BUILD_TYPE=Release, CHIPCAE_BUILD_TESTS=ON,
CHIPCAE_WARNINGS_AS_ERRORS=ON and CMAKE_PREFIX_PATH pointing to an installed
Kokkos. Core headers default to the repository; CHIPCAE_REPOSITORY_ROOT or
CHIPCAE_CORE_INCLUDE supports another checkout or installed headers. Missing
required dependencies fail configuration. A host may use add_subdirectory and
must enable_testing at its root to discover the leaf tests.

Run cmake --build <build> -j2 then ctest --test-dir <build> --output-on-failure
--no-tests=error. The sole fixed aggregate is screen_mesh_patch (12 cases).
fixtures/generate.py independently generates rational synthetic expectations;
the C++ tests retain their prewritten dyadic values, with no engineering tolerance.

Input block IDs must be strictly ascending numeric keys; layer and material keys
must be unique. Layers retain physical input order. Selections are geometrically
unioned within the selected layer; one positive finite step vector applies to the
whole request. Source keys are case sensitive and unique, with source order
retained. Empty selections preserve the original blocks and cells exactly.
Original cell indexing is (j*nx+i)*nz+k. Cell.block indexes the original block
vector, Cell.local enumerates resulting cells within it, and Cell.original maps
back to that block's original cell. Block axes describe the background provenance;
explicit Cell boxes describe refined geometry. These are leaf objects, not frozen
structured-solver arrays or final material block numbers.

Geometry planning and face grouping run on CPU; source moment arithmetic uses
Kokkos device views. Callers own Kokkos initialization and finalization and must
keep it alive during calls. Projection returns an unsuccessful result when the
runtime is uninitialized or finalized; the leaf never initializes or finalizes it. Calls are intended to be serialized. Faces store
cell indices and local backlinks, with normal pointing from left to right and
adjacency on both sides. Half-cell recovery independently evaluates each side.
Source intersections retain both geometric and cell-center load moments.

Deviations and limits: partitioning uses original-cell tiles rather than maximal
merged patch blocks; axes are stored per background block, not flattened offsets.
Face and byte preflight uses a conservative face bound of six boundary faces per
cell plus one face per distinct cell pair (6n + n(n-1)/2, quadratic in n) and may
skip requests that an exact count would admit. A bound that overflows size_t is
rejected as an overflow error, not skipped. Budget applies to refined
candidate storage; baseline preservation still needs memory. Face plane grouping
uses sorted interval scans and can have quadratic cost on large planes. Source
planning scans source/cell pairs. No million-cell scaling or complete process
resource gate is claimed. Source-derived floating products can overflow for
extreme finite inputs; engineering applicability remains unverified. Evidence
currently records aggregate power, with detailed vectors in ProjectionV1; absent
reference differences are placeholders and must not be interpreted as measured
zero errors. Per-stage resource instrumentation and dual checklist reconciliation
remain incomplete. No solver adapter, GPU verification, approved references,
checker lock or numerical signoff is provided. UNVERIFIED items go to Zhiwei.
