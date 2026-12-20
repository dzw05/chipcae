# Receipt acceptance tests (TEST-FIRST)

This leaf contains tests and a deliberately empty **test-only** C++ seam. There
is no production codec, library, public header, solver adapter or registration.
`receipt_tests.cpp` must be replaced with calls to the implementation during the
next pass. The JSON operation names in the test harness are internal test adapter
commands, not a proposed extension of screen/1. Empty results must fail both
positive and negative assertions; they never count as protocol rejections.

The fixed manifest is aggregated into exactly one CTest,
`screen_coupling_receipt`, with labels `screen;M5;numerical` and a 900 s timeout.
Every case is counted, failures are collected, and any missing case, exception,
subprocess timeout or nonzero status makes the aggregate fail. No skip exit code
is configured. Expectations are checked in or independently enumerated, never
learned from codec output. Numerical boundaries use original binary64 hex values;
finite round trips compare bit patterns. Synthetic tests confer no numerical,
engineering, executable capability or product performance certification.

Configure independently with CMake >=3.28 and C++20, HDF5, installed
nlohmann_json >=3.10 and Python 3. Point `CMAKE_PREFIX_PATH` at installed packages
and `SCREEN_REPO_ROOT` at the repository. No dependency is fetched or copied.
`add_subdirectory` uses the same target and one registration under a parent that
has enabled testing. All outputs belong in the binary directory. C++ tests always
compile with warnings as errors.

The public synthetic case bytes and hash expectations reproduce I25@3.2
contract sections 1.2 and 6.1. The generator independently enumerates intersections
and distinguishes geometric moments from injected-power times CV-center moments.
HDF5 materialization is test infrastructure only, with checked write/close status.
The geometry datasets are fragments, not a certified solved audit package.

Remaining implementation-pass work includes wiring the test adapter to real leaf
entry points, generating complete solved method packages from authoritative source
streams, and expanding the audit mutation adapter into concrete HDF5 edits. The
current audit fault recipes describe required subcases; they do not claim those
mutations have reached a production reader. Complete native/operator/model/result
hash projection tests, HMM local replay, independently signed lock integration,
Apple-clang arm64 compilation, full boundaries 5–7 compatibility comparisons and
product resource/speed evidence remain unverified. A red aggregate is not leaf
acceptance. No existing target or protected file has been changed.
