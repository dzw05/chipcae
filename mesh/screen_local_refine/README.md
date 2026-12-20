Test-first acceptance scaffold for the offline V1 local refinement candidate.

The V1 header is local to this leaf. Block material IDs, input block IDs and patch
cell indices occupy distinct fields. `missing_feature.cpp` contains link stubs
only; every operation returns an empty result. Replace these stubs in the later
implementation pass. No solver integration or executable capability is claimed.

The fixed twelve-case manifest runs to completion even when assertions fail.
Synthetic dyadic expectations are exact f8 checks, not engineering tolerances.
The tests distinguish intersection moments from cell-center load moments and
require missing approved numerical references to remain UNVERIFIED with an owner
and provenance. Engineering acceptance remains blocked.

Configure with CMAKE_BUILD_TYPE=Release, CHIPCAE_BUILD_TESTS=ON and
CHIPCAE_WARNINGS_AS_ERRORS=ON, build, then run CTest -R '^screen_mesh_patch$'.
The leaf can also be added with add_subdirectory by a C++ host with testing enabled.
No external numerical dependency is needed by the link stubs. Kokkos kernels,
reference evidence, signed checker locks and million-cell whole-chain resource
acceptance are not implemented or verified by this test-first pass.
