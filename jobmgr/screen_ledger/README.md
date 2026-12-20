# Ledger test-first acceptance

This directory contains tests, deterministic synthetic data, and a compile stub only.
It does not implement a ledger or authorize execution. I25@3.2 final signoff governs;
engineering acceptance, independent numerical verification, product linkage, real samples,
CUDA, performance and macOS compilation remain unverified.

`tests/subject.cpp` is the deliberately empty test adapter. It accepts newline-delimited
JSON and returns an explicit unimplemented observation for every action. No expected
answer or state machine is implemented in it. Replace this stub with a thin binding to
the production leaf in the implementation pass; do not implement the ledger in the adapter.
The initial failures prove the production binding is absent, not correctness of any
future implementation. Later implementation must demonstrate every assertion against
real persistence, subprocesses and evidence verification.

Adapter actions are private test controls, not additions to screen/1. `handle.raw` must
reach the strict production parser unchanged (including duplicate keys). `open` injects
read-only verifier, clock, registered aliases and deterministic fixture/fault hooks.
`poll` advances to the named independently observed barrier. `observe` reads committed
state and external executor counters; it must never manufacture C start evidence from
those counters. `close`/recovery must discard the live ledger and reload the durable
store. `concurrent_handles` starts two callers behind one barrier. Numerical and
canonical actions call production functions. History actions invoke the production
legacy adapter as reopen, list, summary; no in-memory substitute is acceptable.
Material evidence controls install complete synthetic originals; their schema must be
bound to the frozen appendix during implementation. The test executor and these
controls must never be compiled into the production adapter.

Fault injection names identify stop points, not simulated verdicts. Persistence hooks
must cause actual short writes, failed sync/close/install, or child process death.
Process tests require independent exit status, descendant identity/cleanup and lock
release observations. The fixture capabilities C1/a/b and GMG-z-A/B are hash vectors
only. Acceptance execution uses separately injected verifier doubles and cannot enable
those capabilities in production.

Run standalone with CMake 3.28+, C++20 and Python 3, or add this directory to a small
parent CMake project after `enable_testing()`. Configure with `CHIPCAE_BUILD_TESTS=ON`,
build with `cmake --build <external-build> -j2`, then run
`ctest --test-dir <external-build> -R '^screen_coupling_ledger$' --output-on-failure`.
Warnings are errors on the C++ test adapter. Missing compiler/Python fails configuration.
No external production libraries are linked by this compile-stub pass.

The checked-in case-ID inventory is independent of discovery at runtime. The aggregate
requires exact expected/discovered/executed IDs, records every failure, and returns 1
on failure (never 77). CTest registers exactly one test with labels screen;M6;tierA.
Timeout is case count times a full 900-second resource-lock window plus 30 seconds
per case and 60 seconds final overhead; configuration prints the derivation. Each case
starts in an empty external temporary directory. JSON traces, exchange bytes, elapsed
time and child native peak RSS are written in the build directory. These are harness
measurements, not whole-chain performance evidence. Failure traces are retained.
