# Build and dependency options. Optional third-party packages default to OFF so
# the skeleton configures and compiles with a plain C++20 toolchain.

option(CHIPCAE_BUILD_TESTS "Build unit and integration tests" ON)
option(CHIPCAE_BUILD_GUI "Build the Qt6 desktop client" OFF)
option(CHIPCAE_ENABLE_PYTHON "Build Python bindings" OFF)

option(CHIPCAE_ENABLE_KOKKOS "Use Kokkos for on-node parallelism" OFF)
option(CHIPCAE_REQUIRE_KOKKOS "Fail configure if Kokkos is missing (used by CI); default OFF so local builds can still skip material/" OFF)
option(CHIPCAE_ENABLE_METIS "Use METIS for column partitioning" OFF)
option(CHIPCAE_ENABLE_MPI "Use MPI for distributed parallelism" OFF)
option(CHIPCAE_ENABLE_HDF5 "Enable HDF5 / VTKHDF I/O" OFF)
option(CHIPCAE_ENABLE_HYPRE "Enable Hypre linear solvers" OFF)
option(CHIPCAE_ENABLE_PETSC "Enable PETSc linear solvers" OFF)
option(CHIPCAE_ENABLE_JSONCONS "Enable jsoncons for JSON I/O" OFF)
option(CHIPCAE_ENABLE_GRPC "Enable gRPC and protobuf code generation" OFF)
option(CHIPCAE_ENABLE_MFEM "Enable MFEM (conditional; requires prototype P1)" OFF)
option(CHIPCAE_ENABLE_QT "Enable Qt6 (implied by CHIPCAE_BUILD_GUI)" OFF)
option(CHIPCAE_ENABLE_VTK "Enable VTK visualization" OFF)
option(CHIPCAE_ENABLE_OCCT "Enable Open CASCADE (OCCT) CAD import" OFF)
option(CHIPCAE_ENABLE_MUMPS "Enable MUMPS direct solver (optional; dynamic linking only; default OFF)" OFF)
option(CHIPCAE_ENABLE_ECAD "Enable ECAD import (Clipper2 + Expat)" OFF)
option(CHIPCAE_ENABLE_PRECICE "Build the v2 preCICE adapter placeholder" OFF)
option(CHIPCAE_ENABLE_PARTICLES "Link the reserved particle backend into the kernel" OFF)
option(CHIPCAE_BUILD_SCREEN_TOOLS "Build the screen-case native converter tool (tools/screen_native_process); not installed, not a product entry" OFF)

if(CHIPCAE_BUILD_GUI)
    set(CHIPCAE_ENABLE_QT ON CACHE BOOL "Enable Qt6 (implied by CHIPCAE_BUILD_GUI)" FORCE)
endif()
