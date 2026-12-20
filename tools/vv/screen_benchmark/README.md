# Screen benchmark (private schema v1)

This leaf contains deterministic synthetic inputs, durable replay, independent
checks, and CPU TPFA comparisons. It changes no production interface. Synthetic
PASS means harness correctness and specified numerical gates passed. Engineering
applicability remains UNVERIFIED; formal product acceptance is false.

From the repository root:

```sh
cmake -S tools/vv/screen_benchmark -B build/c1218-vv-benchmark -DCHIPCAE_BUILD_TESTS=ON
cmake --build build/c1218-vv-benchmark -j2
ctest --test-dir build/c1218-vv-benchmark --output-on-failure --no-tests=error -R '^screen_vv_benchmark$'
python3 -B tools/vv/screen_benchmark/src/generate.py --seed 1218 --suite interactive --output build/c1218-vv-benchmark/input
python3 -B tools/vv/screen_benchmark/src/replay.py --manifest build/c1218-vv-benchmark/input/manifest-1218-interactive.json --backend synthetic/1 --mode incremental --output build/c1218-vv-benchmark/replay
```

Use a distinct output directory for each mode (`cold`, `rebuild`, `incremental`).
All generated files belong in the build tree or an explicit output directory.
The leaf also supports parent `add_subdirectory`; it registers exactly one CTest,
`screen_vv_benchmark`, TIMEOUT 300, labels `screen;INT;numerical`. The entry runs
the unchanged frozen suites and the additive review regressions;
`aggregate-summary.json` links their results and durable measurements. Nested build
integration tests use plain cmake/ctest names. The aggregate never skips unavailable
production checks: it records mandatory gaps and exercises synthetic branches.

`generate --seed N --suite interactive|batch|thermal --output DIR` writes a
versioned manifest. Interactive has exactly 20 versions (1 initial, 7 power,
5 source moves, 3 cooling, 4 joint), plus separate branch, undo/redo, reopen,
zero/reactivation, same-count changed-axis and commuting copper/source scenarios.
Batch defaults to 32 mixed candidates; the private request API accepts 32 or 64
and same_operator/changed_operator/mixed. Thermal currently emits the same input
sequence; thermal reference cases are separate explicit authorized operations.
Inputs use integer/rational geometry. Expected integration/index/dependency facts
are prewritten fixtures, never generated from solver output.

`replay --manifest FILE --backend NAME --mode cold|rebuild|incremental --output DIR`
freezes each response before an independently authorized rational reconstruction.
The reference rebuilds face conductances and source box intersections from physical
inputs and solves by exact LDL transpose factorization. It checks operator, RHS
and field independently of the tested assembly and Gaussian elimination. Empty
manifests and failed numerical/reference checks produce a failing CLI exit.
`scalar` uses the mean diagonal conductivity as an isotropic coefficient; `diag3`
retains all three coefficients. Both execute the complete edit sequence in the
reconstruction comparison, with incremental/full comparisons at every version.
Cold launches a fresh Python process per version. Forced rebuild and incremental
use a persistent backend. Python's small dense solver is limited to 256 cells.
Each screening request has one native solve. Reference costs and authorization
are separate. Identical request identity returns the frozen result with no solve;
conflicting request IDs or logical files fail without replacement. Immutable
publication uses exclusive file creation. File references reject traversal,
absolute paths, symlinks, size/shape/type/digest mismatches before array allocation.
The current publication model assumes one writer per output directory.

Private `types.hpp` / `backend.hpp` define contiguous in-process arrays and the
capabilities/prepare/execute/collect_evidence lifecycle. The Python adapter retains
actual dependency objects used in execution. M contains geometry only, b contains
boundary conditions, and K owns conductivity and boundary conductances; evidence includes their process-local
identities and input dependency digests. Preparation currently computes candidate
assemblies even for retained objects, so this implementation makes no reuse speedup
claim. Cost accounting must include this overhead. IDs are case-sensitive;
materials/dies/spots sort by UTF-8 bytes, layers and connections retain physical
order. `sorted-json/1` is an explicitly private canonicalization using Python's
standard JSON implementation; it is not the public screen JCS scheme. Raw bytes
use hashlib SHA-256. Binary64 round trips preserve bits, including negative zero.

The independent C++20 executable compares CSR, shared-face and matrix-free products
with identical uniform grids, TPFA equations, diagonal conductivity and Jacobi PC
at 5,000, 50,000 and 100,000 cells. It solves a top-loaded column and audits each
cell's face flux independently, comparing against a long-double resistance
reference. Fields store temperature rise from the fixed datum. It reports actual
iterations, setup/solve/recovery/whole-run wall times, exchange bytes and complete
process-lifetime RSS. The aggregate preserves raw records in
`acceptance/cpu-operator-measurements.json`. These are benchmark operators, not
the real structured implicit operator. No product limit is expanded. Optimized
PC and HMM remain separate experiment descriptions, with no executed results.

Physical gates retain their exact inequalities: relative residual <=3e-10,
cell imbalance <1e-8 W, global and every lateral imbalance <1e-9 W. Signed
nextafter vectors test each boundary. Zero RHS has an explicit zero branch.
Layered reference <=1e-6 K, same-grid rational reference <=1e-5 K, each diag3
nonzero-reference face <=1e-9 relative, copper <=1e-12 relative (exact zero branch),
positive diagonal eigenvalues within Wiener bounds, and MMS order >=1.8 are
separate gates. MMS is a nonuniform variable-coefficient 1D member of a diagonal
3D tensor, with inactive transverse gradients; it does not establish general 3D
MMS accuracy. The exact rational reference is converted once to binary64 for
comparison. Auxiliary abs+relative comparisons never replace physical gates.

Known-broken copies run first: stale RHS/K, indexing, units, mirrored flux,
missing die, duplicate keys, tampered binding, invented reuse, extra native calls
and wrong method. A valid control must pass before each mutation is diagnosed.
Local source readout scans full die support, including unpowered neighbours and
spot-exterior cells. Peak delta >0.1 K or a changed cell flags resolution risk
without an automatic solve. No engineering tolerances are invented.

Reports separate harness/numerical/applicability/cost status, nearest-rank P95,
median/max interactive latency, batch throughput, failures/recovery and net
whole-run savings. Missing qualification criteria/records give no first qualifying
time. Fewer cells alone never establish speedup. The formal million-cell gate
is <=1e9 bytes over complete process lifetime; only scalar boundary records are
tested here, with no million-cell solve or memory acceptance claim.

## Deviations and mandatory gaps

* No accepted merged production revision and signed method/checker manifest were
  supplied. `src/adapters/` has no production adapter. Any requested production
  backend fails CMake explicitly, even if a root path exists; no in-flight branch
  is imported. Structured production evidence needs its real implicit operator.
  HMM convergence needs native residual_dot2 plus independent absolute-W audits.
* The synthetic mesh study executes global structured, layerwise structured and
  layerwise local refinement partitions when requested. Shared partial faces use
  overlap areas. These small dense synthetic meshes do not establish production
  mesh capability. Thermal studies use distinct physical inputs: a solved layered
  resistance column with an analytic center-temperature check, anisotropic
  interlayer gradients, a concentrated source, and a locally refined partition.
* Batch grouping uses actual operator/DOF digests. Multi-RHS is serial per-RHS
  execution; field combination is checked by linear superposition. No fused
  factorization or optimized batch throughput is claimed. Peak values are never
  combined. No optimized-PC, GPU, production HMM or production structured run.
* Original engineering tolerances, signed checker evidence, accepted revisions,
  and stable engineering references remain mandatory gaps. Solver evidence is
  assigned to solver; quantitative engineering tolerances to verification/product.
  Synthetic success cannot remove these gaps or authorize ranking/elimination.

The user-supplied plan's unavailable production linkage and later capabilities
remain explicit limitations. No copied solver implementation, public enums,
root CMake edits, real board data or production solves are included.

Measured request and CLI records persist in `experiment-measurements.jsonl`, beside
`experiment-summary.json`, outside acceptance temporary directories. The summary
links the original TDD and CPU measurement files and accumulates wall time,
failed-attempt time and attempt counts. Each record retains experimental output,
reference costs and mandatory UNVERIFIED gaps with assigned owners. Failure time
is measured, including rejected requests. History scenarios reuse frozen version
responses for undo, redo and reopen; only a new branch adds a screening solve.
