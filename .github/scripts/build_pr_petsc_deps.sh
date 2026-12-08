#!/usr/bin/env bash
# Reuse the locked CPU builder, then verify the root project's discovery order.
# Usage: build_pr_petsc_deps.sh [--verify-only] <prefix>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
cpu="$repo/tests/integration/mesh_p1/ci"
verify_only=false
if [[ ${1-} == --verify-only ]]; then
  verify_only=true
  shift
fi
if [[ $# -ne 1 || -z $1 ]]; then
  echo "Usage: $0 [--verify-only] <prefix>" >&2
  exit 2
fi
prefix=$(realpath -m "$1")
# The reused builder enforces worktree/staging/tracked-file boundaries before
# changing anything. Use a dedicated prefix, separate from nightly CPU builds.
export PETSC_DIR="$prefix" PETSC_ARCH=''
if [[ $verify_only == true || -f "$prefix/.k1-ready" ]]; then
  bash "$cpu/build_deps_cpu.sh" --verify-only "$prefix"
else
  bash "$cpu/build_deps_cpu.sh" "$prefix"
  # Only these four modules are exposed: MFEM's FindHDF5 must not shadow
  # CMake's own FindHDF5 when the root project discovers HDF5 before MFEM.
  source "$cpu/deps.lock"
  modules="$repo/build-k1-deps/src/mfem-$MFEM_VERSION/config/cmake/modules"
  mkdir -p "$prefix/share/pr-petsc/cmake"
  for module in FindPETSc.cmake FindPackageMultipass.cmake ResolveCompilerPaths.cmake CorrectWindowsPaths.cmake; do
    install -m 644 "$modules/$module" "$prefix/share/pr-petsc/cmake/$module"
  done
fi
for module in FindPETSc.cmake FindPackageMultipass.cmake ResolveCompilerPaths.cmake CorrectWindowsPaths.cmake; do
  test -s "$prefix/share/pr-petsc/cmake/$module"
done
# The CPU builder runs full manifest and capability verification after a cold
# install; restored prefixes take its explicit verify-only path above.
smoke=$(mktemp -d "${RUNNER_TEMP:-/tmp}/pr-petsc-smoke.XXXXXX")
trap 'rm -rf "$smoke"' EXIT
cat > "$smoke/CMakeLists.txt" <<'CMAKE'
cmake_minimum_required(VERSION 3.28)
project(pr_petsc_smoke LANGUAGES C CXX)
find_package(MPI REQUIRED COMPONENTS CXX)
find_package(HDF5 REQUIRED COMPONENTS C)
find_package(PETSc REQUIRED)
find_package(MFEM CONFIG REQUIRED)
find_package(jsoncons REQUIRED)
if(NOT MFEM_USE_PETSC)
    message(FATAL_ERROR "MFEM must export PETSc support")
endif()
add_executable(pr_petsc_smoke main.cpp)
target_include_directories(pr_petsc_smoke PRIVATE ${PETSC_INCLUDES} ${HDF5_INCLUDE_DIRS})
target_link_libraries(pr_petsc_smoke PRIVATE mfem MPI::MPI_CXX ${PETSC_LIBRARIES} ${HDF5_LIBRARIES})
CMAKE
cat > "$smoke/main.cpp" <<'CPP'
#include <mfem.hpp>
#include <petsc.h>
#include <hdf5.h>
int main(int argc, char** argv) {
    static_assert(sizeof(mfem::PetscParMatrix) > 0);
    unsigned major, minor, release;
    if (H5get_libversion(&major, &minor, &release) < 0) return 1;
    const auto initialized = PetscInitialize(&argc, &argv, nullptr, nullptr);
    return initialized ? initialized : PetscFinalize();
}
CPP
cmake -S "$smoke" -B "$smoke/build" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$prefix" \
  -DCMAKE_MODULE_PATH="$prefix/share/pr-petsc/cmake" \
  -DPETSC_DIR="$prefix" -DPETSC_ARCH:STRING=''
cmake --build "$smoke/build" --parallel 2
echo "PR PETSc prefix and root discovery/link order verified: $prefix"
