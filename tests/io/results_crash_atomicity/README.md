# Results and event-log process-death acceptance

These two public-API tests exercise real files and child processes. They catch
publication of incomplete final results, manifests referring to incomplete steps,
changes to other complete steps during same-directory rewrites, and incorrect
read-only log scanning or torn-tail recovery. No production behavior is changed.

Boundary case 5 follows the brief's 2026-12-10 09:12 revision (M5 09:00
ruling, approved 09:06). Without a published manifest, restarting the same run
must rewrite the selected step and preserve other complete steps. With a
published manifest, constructing a writer must throw `std::exception` (or a
derived exception); every directory entry and every file's SHA-256 and byte
count must remain unchanged, including residual temporary files. No published
manifest is removed. The original brief contradicted the existing finalized-run
contract; this revised requirement resolves that contradiction without a product
fix. Same-directory resumption/adoption of published steps remains outside scope.

The original test-first measurements used product baseline
`7c1ca98c20f161efdfff96fab20ecd77cea237bd` and failed the superseded unconditional
restart requirement. This implementation resumed at merge HEAD
`38a69b37fb5baf27e61060264be8538257348899`, with local origin/main at
`9813aa24bf7b20229aef450aa06c62074981fe7b`; neither is the brief's `ad98a848`.

## Coverage

- `iorca_results_kill`: exactly 240 milestone cases (12 milestones, 20 delays
  at 250 microsecond increments), plus 60 random cases. Seed `0xCA3E2026`,
  xorshift32 delays modulo 400001 microseconds. Each child writes steps 0–3,
  then finalizes once. Milestones mark before/after each write, after summaries
  for steps 0–2, and after the final manifest publication (milestone 11).
  All final step files are enumerated independently of manifest membership.
  Every coordinate, connectivity entry and all seven requested fields are
  checked against independent formulas (floating absolute tolerance 1e-12,
  finite values required; integers exact). Manifests use the repository's jsoncons
  parser and the [test reader contract](#test-reader-contract) below.
  Checks cover complete JSON, schema, fixture step count, number/time/path,
  ordering and referenced files. A deterministic compatibility control accepts
  reordered/extended members, whitespace, escaped paths and entries over 4096 bytes;
  negative controls retain malformed JSON, metadata and incomplete-file rejection.
  Missing/stale manifests and residual temporary files are permitted.
  Restart selects the latest observed pre-write step, defaults to 0 before
  the first milestone, and selects 3 after completion. Other complete steps
  are hashed with public `file_sha256` before restart and checked afterward.
  At least one unpublished restart must check another complete step, so this
  preservation assertion cannot silently pass without a sample.
  Published runs instead check constructor rejection and unchanged entries,
  hashes and byte counts for all files, including stackup, manifest and `.tmp`.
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

## Test reader contract

This section describes only the manifest reader in `test_results_kill.cpp`.
It does not define or extend the frozen I6 manifest interface. The authoritative
schema remains [schema/manifest-1.schema.json](../../../schema/manifest-1.schema.json);
interface clarifications must follow the frozen-interface process.

The test reader requires a JSON object with the exact `schema_version` string
`chipcae.results/1.0` and a `steps` array. Each step must have a nonnegative
integer `n`, a finite numeric `time` in seconds, and a nonempty run-relative
`file` string referring to a fully published step. Requiring `time` here is a
test-reader assumption about this writer's output, not an additional schema
requirement. The reader accepts JSON whitespace, object member reordering,
equivalent string escapes, and additional members (including nested values).
It imposes no serialized step-entry byte limit. Its compatibility control
exercises those representations, including an entry over 4096 bytes.

The nonempty array, four-step count/range, increasing order, formula times, and
`out/step-N.vtkhdf` names are expectations for this particular fixture. The
reader checks only the fields needed by these assertions; it is not a complete
manifest-schema validator. It uses the repository's vendored jsoncons headers
even when optional JSON I/O is disabled.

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

Milestone 11 deterministically exercises the published-run rejection branch,
including natural completions. Early milestones exercise the unpublished-run
rewrite branch; scheduling determines their observed file state.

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
Only the named related regression selection is run; the full suite belongs to CI.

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
and `null` means none were measurable. Adoption is observed only for successful
unpublished-run restarts with other complete steps. Published-run rejection is
expected and contributes no adoption sample. `restart_cases_no_manifest` and
`restart_cases_published` count the two revised boundary-5 branches.

Unresolved brief ambiguities: the truncation requirement names both 20 samples
and 17 offsets. The provisional implementation uses 17 distinct within-record
offsets distributed across the three named records plus three additional cuts
at repeated offsets (20 torn samples), with boundary controls in addition.
The random event-log delay range is unspecified; provisionally it uses the
results test's inclusive 0–400 ms range. Clarification was requested; these
choices preserve both sample counts and the required framing coverage.

The manifest scan consumes the test reader contract above through a full
JSON parser, independently of the writer's serialization. These tests cover
process death only, with no claim about power-loss/kernel-crash durability or fsync guarantees. They
use no timing threshold and cannot guarantee an internal write phase was hit.
Linux/macOS POSIX APIs are used; macOS execution requires its own runner.

After an unmodified passing run, temporarily route residual `.vtkhdf.tmp` files
through the same complete-step reader and assertions. Incomplete temporary files
must fail this direct-`.tmp` read mutation. Restore the source, rebuild and rerun
the named regression selection; mutation code must never enter the commit.
Raw commands, measured counters, wall times and mutation evidence are retained
in the task's external evidence logs.

## Revised-boundary verification

The Release selection above passed 16/16 with zero skips/timeouts before the
mutation (82.03 s), and again after restoring and rebuilding (80.59 s). The final
run attempted all 600 process cases: 201 results and 205 event-log SIGKILL exits;
the other 194 children completed naturally. Results restart branches counted
22 unpublished rewrites and 278 published rejections with unchanged files.
The 20 deterministic torn samples and five boundary controls also passed.

The direct-`.tmp` read mutation failed 98 cases (CTest exit 8, 27.34 s), including
reads of actual zero-byte and partially written residual files. The source was
restored byte-for-byte before final verification. Both C++ files passed pinned
clang-format 23.1.5 checks. All selected timeouts remain unchanged.
The 284 distinct failures in the original selected-run evidence all had a
published manifest and therefore map to revised branch 5b; fresh branch counts
vary with scheduling and are reported separately.
