#!/usr/bin/env bash
# CI-only installation glue. Product dependency pins/builders stay authoritative.
set -euo pipefail
group=${1:?gate ID required}
prefix=${2:?prefix required}
source tests/integration/mesh_p1/ci/deps.lock
mkdir -p "$prefix"
case "$group" in
  petsc-fvm-gate|occt-step-gate|realcase-synthetic-gate)
    bash .github/scripts/build_pr_petsc_deps.sh "$prefix"
    ;;
  *)
    if [[ ! -f "$prefix/share/cmake/jsoncons/jsonconsConfig.cmake" ]]; then
      work="$RUNNER_TEMP/cleanup-jsoncons"
      mkdir -p "$work/src"
      curl --fail --location --retry 3 "$JSONCONS_URL" -o "$work/source.tar.gz"
      tar -xzf "$work/source.tar.gz" -C "$work/src" --strip-components=1
      cmake -S "$work/src" -B "$work/build" -G Ninja \
        -DJSONCONS_BUILD_TESTS=OFF -DCMAKE_INSTALL_PREFIX="$prefix"
      cmake --build "$work/build" --parallel 2
      cmake --install "$work/build"
    fi
    ;;
esac
case "$group" in
  occt-step-gate|realcase-synthetic-gate)
    # Derive the source release from the existing shared-OCCT package lock.
    # This works across ubuntu-latest image upgrades without changing the pin.
    version=${SYSTEM_OCCT_VERSION%%+*}
    if [[ ! -f "$prefix/lib/cmake/opencascade/OpenCASCADEConfig.cmake" ]]; then
      work="$RUNNER_TEMP/cleanup-occt"
      mkdir -p "$work/src"
      curl --fail --location --retry 3 \
        "https://github.com/Open-Cascade-SAS/OCCT/archive/refs/tags/V${version//./_}.tar.gz" \
        -o "$work/source.tar.gz"
      tar -xzf "$work/source.tar.gz" -C "$work/src" --strip-components=1
      cmake -S "$work/src" -B "$work/build" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DBUILD_LIBRARY_TYPE=Shared -DBUILD_MODULE_Draw=OFF \
        -DUSE_TCL=OFF -DUSE_TK=OFF -DUSE_FREETYPE=OFF -DUSE_FREEIMAGE=OFF \
        -DUSE_TBB=OFF -DUSE_VTK=OFF
      cmake --build "$work/build" --parallel 2
      cmake --install "$work/build"
    fi
    test -f "$prefix/lib/libTKernel.so"
    ;;
esac
