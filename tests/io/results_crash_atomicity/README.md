# Results and event-log process-death acceptance

These two public-API tests exercise real files and child processes. They catch
publication of incomplete final results, manifests referring to incomplete steps,
changes to other complete steps during same-directory rewrites, and incorrect
read-only log scanning or torn-tail recovery. No production behavior is changed.

**BLOCKED (boundary case 6):** on baseline
`7c1ca98c20f161efdfff96fab20ecd77cea237bd`, `ResultsWriter` refuses any run
containing `manifest.json`. Boundary case 5 requires reopening exactly that
same directory. `iorca_results_kill` keeps this assertion and reports
`boundary 5: same-directory restart/rewrite ... must succeed
(manifest_present=true): results collective operation failed`.
A separate M5 product-fix card is required. The test never removes a published
manifest to permit restart. HEAD and local origin/main both identified this
baseline; the brief's `ad98a848` is not the checkout tested.

Implementation follow-up stopped under boundary case 6 after confirming the
constructor's existing-manifest rejection in `io/src/vtkhdf_results.cpp`.
Making boundary case 5 pass requires a product change outside this card's
allowed files; no test-only workaround is permitted. The retained selected-run
log reports 15 Passed, 1 Failed, 0 Skipped in 60.70 seconds, with all 284
results-case failures at this restart check. These are test-first measurements;
the follow-up did not rerun the known failure or perform the deferred mutation.
The five test files remain committed in `124d5eb9`; assertions are unchanged.
At follow-up inspection, local origin/main had advanced to `9f92e482`, which
was not the baseline used for those measurements. A separate M5 product-fix
card remains required before this evidence card can pass.

## Coverage

- `iorca_results_kill`: exactly 240 milestone cases (12 milestones, 20 delays
  at 250 microsecond increments), plus 60 random cases. Seed `0xCA3E2026`,
  xorshift32 delays modulo 400001 microseconds. Each child writes steps 0–3,
  with milestones immediately before/after each write and after each finalize.
  All final step files are enumerated independently of manifest membership.
  Every coordinate, connectivity entry and all seven requested fields are
  checked against independent formulas (floating absolute tolerance 1e-12,
  finite values required; integers exact). Manifests have framing, schema,
  bounded/nonempty step-array, number/time/path, ordering and referenced-file
  checks. Missing/stale manifests and residual temporary files are permitted.
  Restart selects the latest observed pre-write step, defaults to 0 before
  the first milestone, and selects 3 after completion. Other complete steps
  are hashed with public `file_sha256` before restart and checked afterward.
- `iorca_eventlog_kill`: exactly 200 milestone cases (startup plus 1000-event
  increments through 19000, 10 delays at 100 microsecond increments), plus
  100 random cases. Seed `0xE73A2026`, same delay generator/range. Children
  append formula Progress events 1–20000. Readers must return exactly 1..L,
  with every payload field checked (floating values exactly equal as required
  by the brief), without changing original bytes, hash, existence or directory
  entries. Recovery must retain exactly the independently calculated prefix
  (`69 + len("w" + decimal(seq))` bytes per record), back up precisely the
  trailing bytes at the required offset, and append/reread event L+1.
- Twenty deterministic torn logs use a separately validated complete log.
  Cuts cover partial magic, length, CRC and body in records 1, 5000, 19999.
  Five separate complete-boundary controls cover 0, 1, 5000, 19999, 20000
  completed records and require no corrupt backup.

Each executable owns its process/descriptor/temporary-directory RAII helpers.
`posix_spawn(argv[0], ...)` passes a pipe descriptor with portable file actions;
unused pipe ends are closed. Monotonic deadlines, pipe polling and milestone
bytes synchronize the delays. Observations include bytes received during the
delay and between the last poll and reaping. EINTR, EOF, spawn/poll/read/wait
errors are handled explicitly. Normal exit zero and SIGKILL are both checked;
exception cleanup kills/reaps any live child before deleting its fixture.
Every process case logs index, seed, delay, requested/observed milestones,
raw wait status and sorted residual names before fixture cleanup. Cases retain
failures while completing the scheduled matrix; none are skipped.

## Reproduction

Use the environment's build-slot wrappers, plain command names, at most -j2,
and MemAvailable of at least 3 GB. Configure a Release build:

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_BUILD_TESTS=ON \
  -DCHIPCAE_RESULTS_FAULT_INJECTION=ON
ninja -C build-release -j2 chipcae_io \
  chipcae_autotest_tests_io_results_crash_atomicity_iorca_results_kill \
  chipcae_autotest_tests_io_results_crash_atomicity_iorca_eventlog_kill
ctest --test-dir build-release -j1 -V --output-on-failure -R '^iorca_'
```

The boundary-5 failure is deterministic for milestone 11 (and every case where
any child finalize published a manifest), even if the child naturally exits.
Runtime scheduling determines the exact earlier failing case index.

The Python interpreter configured by CMake needs h5py, numpy and VTK 9.7.2
for the existing readback regressions. Build their executables before the
specified selection:

```sh
ninja -C build-release -j2 chipcae_test_event_log chipcae_write_results \
  s2_cut_minimal iose_tool iowt_write_timing_tests \
  chipcae_autotest_tests_io_eventlog_completion_scan_evscan_completion_scan \
  chipcae_autotest_tests_io_eventlog_crc_fast_evcrc_crc_fast \
  chipcae_autotest_tests_io_file_stream_sha256_iofsha_file_stream_sha256
ctest --test-dir build-release -j1 --output-on-failure \
  -R 'iorca_|iowt_|iose_|iofsha_|evscan_|evcrc_|^event_log$|vtkhdf_results_serial|cut_results_serial'
```

Use pinned clang-format 23.1.5 with `-i`, then `--dry-run --Werror` on both
new C++ files. Preserve CTest output outside temporary fixtures (`-V` also
preserves counters from passing tests); generated data are always removed.
No full-suite run is needed for this test-first card.

## Metrics and limits

Each test prints the requested JSON counters and wall-clock seconds, with zero
for the other executable's counters. `scheduled_*` is the intended matrix,
`attempts_*` counts successful spawns, and `kills_*` counts actual SIGKILL
terminations from wait status. Natural completions are checked controls.
`killed_mid_tmp` and `killed_mid_manifest` describe observed residual temporary
files; milestones/residuals do not identify the precise internal instruction
at death. `manifest_behind_steps` counts cases with complete unlisted steps;
`complete_unlisted_steps` counts those steps. `torn_tails` includes timed and
deterministic samples. No counter is a timing/performance gate.

`resume_manifest_adopts_old_steps` is informational, never asserted. Each
successful restart with other complete files reports its observation; aggregate
`true` means at least one adopted them, `false` means observations all did not,
and `null` means none were measurable. Published-manifest constructor failures
currently prevent those observations in the relevant cases.

Unresolved brief ambiguities: the truncation requirement names both 20 samples
and 17 offsets. The provisional implementation uses 17 distinct within-record
offsets distributed across the three named records plus three additional cuts
at repeated offsets (20 torn samples), with boundary controls in addition.
The random event-log delay range is unspecified; provisionally it uses the
results test's inclusive 0–400 ms range. Clarification was requested; these
choices preserve both sample counts and the required framing coverage.

The manifest scan validates the writer's bounded step-entry representation;
it is not a general JSON parser. These tests cover process death only, with
no claim about power-loss/kernel-crash durability or fsync guarantees. They
use no timing threshold and cannot guarantee an internal write phase was hit.
Linux/macOS POSIX APIs are used; macOS execution requires its own runner.

The temporary direct-`.tmp` read mutation check is deferred until an unmodified
acceptance run passes. This baseline fails the preserved restart assertion,
so running a mutation now would not provide a useful additional red result.
