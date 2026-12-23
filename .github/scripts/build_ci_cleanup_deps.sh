#!/usr/bin/env bash
# CI-only installation glue. Product dependency pins/builders stay authoritative.
set -euo pipefail
group=${1:?gate ID required}
prefix=${2:?prefix required}
source tests/integration/mesh_p1/ci/deps.lock
mkdir -p "$prefix"
case "$group" in
  occt-step-gate)
    bash .github/scripts/build_pr_petsc_deps.sh "$prefix"
    ;;
  *)
    echo "Unsupported gate: $group" >&2
    exit 2
    ;;
esac
case "$group" in
  occt-step-gate)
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
    # The shared helper accepts Linux and macOS shared-library installations.
    test -f "$prefix/lib/libTKernel.so" || test -f "$prefix/lib/libTKernel.dylib"
    ;;
esac
