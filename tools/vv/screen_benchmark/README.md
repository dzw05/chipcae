# Screen benchmark acceptance tests (red phase)

This directory contains tests and one deliberately unimplemented Python API stub.
It provides no generator, replay engine, independent checker, report implementation,
production adapter or synthetic solver. The C++20 program only supplies independent
binary64 boundary vectors; it is not a backend. No product behavior is changed.

Run from the repository root:

```sh
cmake -S tools/vv/screen_benchmark -B build/c1218-vv-benchmark -DCHIPCAE_BUILD_TESTS=ON
cmake --build build/c1218-vv-benchmark -j2
ctest --test-dir build/c1218-vv-benchmark --output-on-failure --no-tests=error -R '^screen_vv_benchmark$'
```

There is exactly one CTest entry, with a 300 second timeout and labels
`screen;INT;numerical`. Tests use standard-library Python and independent C++20
numerical vectors, compiled with warnings as errors. Results and temporary files
stay below the binary directory. A parent project can enable testing and use
`add_subdirectory` on this directory; no source copying is needed. Root project
discovery does not currently include this leaf and is outside this card's scope.

The future implementation can replace `src/benchmark.py::request(operation,
payload, output)` while retaining the tests. This is a benchmark-only test seam,
not a public screen contract. Operations are named at each behavioral test call;
returned dictionaries and side effects are asserted there. It intentionally returns
None today so missing behavior fails an assertion, without an import or compile
failure. Payloads define the intended generation/replay requests; actual command
line frontends remain unimplemented and are not claimed as covered here.

The fixtures are synthetic and hand written. Index maps cover all 24 cells of a
2 by 3 by 4 grid. Thermal facts use rational volumes, moments, a two-layer series
resistance, an independently solvable 2 by 2 system and diagonal affine flux.
The dependency table uses a fixed geometric selection: power changes retain M;
source moves rebuild source integration M; copper changes alter conductivity with
fixed axes and boundary coefficients. Other edits may require a different table.

Mutation tests run first. Each requires an accepted valid control before checking
a known-broken copy and its specific diagnostic. They cannot yet demonstrate
checker sensitivity because the checker is absent. All test groups still run,
and empty groups, skips and missing mandatory branches cannot pass the aggregate.
The threshold tests preserve strict versus inclusive comparisons, adjacent
binary64 values and both signs. Only auxiliary quantities use the general
absolute/relative tolerance.

Comparisons require identical discretization, controls and fixed PC across CSR,
shared-face and matrix-free experiments before optimized PC experiments. HMM is
a separate cross-discretization comparison. No accepted production revision is
linked or imported. The required production-dependency failure is a red behavior
test, not an implemented CMake production dependency switch.

Unsupported later mesh capabilities, absent signed method checkers, original
engineering tolerances and accepted backend revisions must remain UNVERIFIED.
Missing numerical evidence belongs to the solver group; quantitative engineering
tolerances belong to verification/product. Synthetic harness correctness cannot
establish engineering applicability or formal product acceptance. Cost tests
require full process lifetime RSS, failure/recovery costs and all stages, separate
interactive latency and batch throughput, declared nearest-rank P95, and no
qualification time without qualification criteria. No million-cell solve is run:
the formal 1e9-byte gate is exercised with scalar boundary records.

Build integration assertions configure a small parent project and inspect CTest's
JSON registry. A separate assertion requests the future CMake controls
`SCREEN_BENCHMARK_BACKEND=structured` and
`SCREEN_BENCHMARK_ACCEPTED_BACKEND_ROOT=<missing>`; configuration currently
succeeds while warning that these variables are unused. This is an intentional
red test for silent omission of a requested dependency. It adds no production
configuration behavior. These nested commands use plain cmake/ctest names.

The mutation control is a separate two-node thermal network, not a truncated
24-cell physical case. Unit ground conductances and one unit shared conductance
give A=[[2,-1],[-1,2]], b=[1,0], x=[2/3,1/3]; independent outward powers balance
both nodes. The 3D source/readout scenarios use the full synthetic case instead.
