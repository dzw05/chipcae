# Screen ledger implementation status

This is an incomplete internal leaf implementation of I25@3.2. It is **not ready for
product integration** and does not satisfy the coupling-ledger brief. The frozen
final signoff governs; numerical engineering acceptance remains UNVERIFIED.

`Ledger::handle` parses commands and returns screen/1 envelopes. `Adapters` supplies
trusted capability lookup, deterministic planning, read-only start-evidence verification,
and execution ownership. Without these integrations submit cannot dispatch. The test
adapter currently supplies none of them. Fixture capability names never authorize
execution. `Process` directly uses PosixSpawner start/terminate/reap and always refuses
to attest complete tree cleanup: direct-child reaping does not prove containment.

Implemented foundations include serialized mutation, a persistent exclusive writer
lock, immutable non-overwriting transaction installation, file and directory sync,
request comparison before BUSY, persistent first write-request decisions, reservation
before intent and handoff, once-only reservation conversion from verified start
originals, cancellation barrier before termination, typed canonical digests, published
numeric gate boundaries, non-square index conversion, and native legacy manifest
listing/summary with missing-field provenance. These are implementation statements,
not claims that the execution acceptance scenarios have passed.

Persistence layout is `writer.lock`, `transactions/<sequence>.json`, and `objects/`.
Each transaction contains a complete state snapshot, its digest and previous transaction
byte digest. The exclusive transaction record is the visibility boundary. Recovery
validates the chain and reloads decisions; it never invokes launch. Temporary objects
are ignored. Installation or commit failures block further writes in the live instance.
The caller must provide an exclusively controlled root directory.

Remaining work is substantial: complete closed nested schema/type validation and full
stable multi-error diagnostics; aliases and per-task/per-design cumulative limits;
all required execution request/intent records; independent process instance/resource
lock/tree containment; authenticated original evidence retention; pre-intent exclusive
NOT_CALLED closure; immutable streaming attachment installation; receipt/failure and
plan/construction validation; atomic result binding/index/cost publication and indexed
readback isolation; and all private subprocess/fault controls. `seal_file` currently
rejects attachments larger than 1 MiB rather than buffering arbitrary files. No result
publication path is enabled. Queryability and eligibility remain false.

The legacy adapter reads only the declared native manifest schema and preserves bytes
and native IDs; it never handles new receipts. Compatibility with the complete old
product history chain has not been demonstrated. The private acceptance adapter reports
unsupported controls explicitly. Some acceptance scenarios can pass while submit is
rejected because their assertions only inspect unchanged counters; such passes are not
execution/fault-injection coverage. The checked-in acceptance assertions and inventory
are unchanged.

Standalone verification uses an external build directory:

```sh
cmake -S jobmgr/screen_ledger -B "$out" -DCHIPCAE_BUILD_TESTS=ON -DSCREEN_REPO_ROOT="$PWD" -DCMAKE_BUILD_TYPE=Release
cmake --build "$out" -j2
ctest --test-dir "$out" -j2 -V --output-on-failure --no-tests=error -R '^screen_coupling_ledger$' --output-junit "$out/result.xml"
```

Parent builds may use add_subdirectory after enable_testing. Dependencies reuse existing
targets or same-tree sources, never copies. jsoncons is found as a supported CMake
package or from the same-tree dependency. Private spawner/streaming headers require
SCREEN_REPO_ROOT even when installed public libraries exist. Missing dependencies fail
configuration. All compiled sources use C++20 and warnings as errors. Exactly one CTest
is registered with labels screen;M6;tierA, timeout 209*(900+30)+60=194430 seconds.

macOS Apple clang arm64, real SCREEN_SAMPLE, product linkage, independent numerical
verification/dual signatures, CUDA, old-chain compatibility and whole-chain performance
remain unverified. Harness elapsed time/exchange bytes/native child RSS measure only
the harness. No engineering or performance acceptance is claimed.
