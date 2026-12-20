TEST-FIRST scaffold for internal screen_compare_view/1, namespace
chipcae::desktop::screen_compare_v1. No screen/1 extensions or product entry.
CompareView.hpp contains only the compile scaffold; every operation is unimplemented.

Fixtures are small synthetic display vectors, not thermal fields. Regenerate inputs
with `python3 fixtures/generate_synthetic.py`; expected files are handwritten and are
never generated from component output. Port records are observable localization
calls; real Qt children and VTK mapper/LUT/scalar-bar objects are separately required.
Widget object names in the acceptance driver define the internal UI test seam.

Configure this leaf with a compatible desktop SDK using CHIPCAE_SDK_PREFIX and
CMAKE_CXX_COMPILER/CMAKE_C_COMPILER. Build Release with CHIPCAE_BUILD_TESTS=ON,
then run `ctest --test-dir <build> --output-on-failure --no-tests=error -R '^screen_desktop_compare$'`.
Xvfb is required; dependencies and a missing display fail rather than skip.
The same leaf supports add_subdirectory; the host must call enable_testing().

compare-metrics.json and CTest logs stay in the build directory. Measurements are
leaf evidence only, not the complete-process resource gate. Engineering evidence,
real D-object adapter, original checker, real board, signed tolerances and product
wiring remain UNVERIFIED; synthetic functional tests cannot certify them.
No solver or submit path is provided. A later product binding must enforce the
confirmed preview_sha256. This test-only change does not release that capability.
