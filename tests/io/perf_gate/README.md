# Relative IO performance gates

These tests guard large regressions using synthetic data and independent references
in the same process. They exercise existing public APIs and should pass on the
unmodified baseline. No production changes or additional dependencies are needed.
CTest registers exactly `iopg_results_ratio` and `iopg_eventlog_ratio`, labelled
`tierA`, with timeout 300 seconds, only with HDF5 in Release or RelWithDebInfo.

## Measurement and gates

Results use N=51,200 and N=204,800 independent hex cells. Points and U have 24N
doubles, T has 8N doubles, connectivity has 8N signed 64-bit indices, and each
cell field has N elements (signed 32-bit layer/material/kind, signed 64-bit gids,
double volume). Coordinates are `0.001*(i%1000)+double(i/3000)`, connectivity/gids
are sequential, and T/U/layer/material/kind/volume are 300/1e-6/1/2/0/1e-12.
Other partitions and optional diagnostics are empty. The stackup file contains `{}`.
Before timing, the library round trip checks every points and T value to absolute
1e-12 tolerance, rejecting nonfinite values. The independent reference round trip
checks exactly nine datasets, their types/counts and all bytes.

Each scale runs seven rounds, ordered library write, raw write, library read, raw
read. The library clocks enclose only `write_step(0,0.0,step)` and
`read_hex({"T","U","layer_id","material_id","cell_kind","elem_gid","volume"})`.
Writer/reader construction and finalize are excluded; the returned partition stays
alive until the read clock stops. Raw HDF5 clocks include file creation/opening,
nine complete one-dimensional datasets, per-dataset buffer allocation on read, and
all closes. The raw dataset set is Points, Connectivity, T, U, layer_id,
material_id, cell_kind, elem_gid and volume. Library metadata/layout overhead is
intentionally part of the ratio; total HDF5 file sizes need not match.

Events use 100,000 Progress records, i=0..N-1: seq=i, wall_ns=1000*i, window=i,
time=0.5*i, dt=0.5, fraction=i/N, message="w"+i. An untimed complete scan first
checks N callbacks and every record's sequence, timestamp and Progress values.
Each round uses a fresh file, timing writer construction, event construction,
N appends, close and destruction. The reference performs
exactly N binary writes and flushes, including stream opening and closing in its
clock. Given actual library size B, the first B%N blocks have B/N+1 bytes and the
rest B/N bytes. Its size is checked outside timing. This corrects the archived
benchmark's dropped remainder. The scan uses a fresh reader constructed outside
timing and `for_each(0,nullptr,callback)` with a counting callback returning true;
the count must equal N after each scan.

Round zero is discarded. Each median sorts the six remaining samples and averages
the middle two. Ratios divide medians, not individual samples. Limits are inclusive:
write/raw-write <=7.0 and read/raw-read <=3.5 at both scales, append/raw-append
<=5.0, scan/append <=1.0. Nonfinite ratios fail. Both executables assert the gate
predicate on (7.01,7.0), (7.0,7.0), (0.5,3.5), and (NaN,3.5).
Every raw median must be >=1 ms, otherwise the test fails with an increase-N
message. This lower bound diagnoses an ineffective reference, not product speed.

Each test prints one JSON line before checking thresholds. Results fields are
`write_ratio_51200`, `write_ratio_204800`, `read_ratio_51200`, `read_ratio_204800`,
and `write_scale_growth`; event fields are `append_ratio` and `scan_over_append`.
Only write_scale_growth is informational. Median seconds are diagnostic stderr.
Temporary directories are unique and cleaned by RAII on success and exceptions;
round files are removed outside timing to bound disk use.

## Run and validate

Require at least 3 GB available memory, HDF5, and Python regression dependencies
(h5py, numpy, vtk==9.7.2). Use the build-slot wrappers on PATH where provided:

```sh
cmake -S . -B build-iopg -G Ninja -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_BUILD_TESTS=ON
ninja -C build-iopg -j2 chipcae_io chipcae_autotest_tests_io_perf_gate_iopg_results_ratio chipcae_autotest_tests_io_perf_gate_iopg_eventlog_ratio
ctest --test-dir build-iopg -R 'iopg_' --output-on-failure -V
```

Check registration with `ctest -N` (or `--show-only=json-v1`): two tests, tierA,
timeout 300; Debug and HDF5-off configurations must register neither.
Build the selected regression executables before running:

```sh
ctest --test-dir build-iopg -j1 -R 'iopg_|iowt_|iose_|iofsha_|evscan_|evcrc_|^event_log$|vtkhdf_results_serial|cut_results_serial' --output-on-failure
```

Mutation checks are temporary test-source edits, never committed:

1. Inside the library write clock, deep-copy the entire ResultsStep six additional
   times. Keep copies observable (for example read their buffers through volatile
   loads), include their destruction in timing, then run iopg_results_ratio. It must
   fail the write_ratio assertion, not a correctness check or compilation error.
2. After every append, open the file with a fresh binary ifstream, read its header,
   and close it; check stream operations. Run iopg_eventlog_ratio. It must fail the
   append_ratio assertion.
3. Restore each source, rebuild, and require both normal tests green. If a mutation
   stays green, report an acceptance blocker; do not tighten/loosen limits to hide it.

Record uptime before/after 20 consecutive normal runs and 10 consecutive runs
with four bounded CPU workers active throughout (for example timeout-controlled
sha256sum on /dev/zero). Always stop workers. Preserve verbose JSON and every
failure, including failures during repeated runs; never retry until green, select
minimum timings, reduce repetitions, skip, or raise thresholds. If a normal gate
fails consistently, verify measurement parity and report BLOCKED with the measured
ratios and baseline discrepancy. The archived measured baseline was ad98a848;
the test development branch starts at 9f92e482.

## Limits

These wide thresholds target major slowdowns, not 10% changes. Filesystem caches,
CPU scheduling and concurrent load can still affect ratios. No exclusive machine,
load-based skip or platform-specific load query is used. The large fixture needs
hundreds of MB of memory plus filesystem cache. Ratios include library metadata
and layout work absent from the raw reference. Scan/append can improve when append
slows, so it alone does not guard absolute scan performance; append_ratio and the
separate evcrc tests provide complementary coverage. Growth has no threshold.

## Baseline validation status

Acceptance is **BLOCKED** by baseline stability at the required write_ratio limit
of 7.0. The review correction restores that limit; recalibration to 11.0 did not
satisfy the acceptance contract. Both tests remain registered as tierA as required
by the brief. Do not skip the failing gate or widen its limit to obtain acceptance.

Validation on baseline 9f92e482 found results-write failures in 17 of 20 normal
runs and all 10 runs with four CPU workers. Large-scale write ratios ranged from
6.54491329 to 8.29515131 normally and 7.22988079 to 8.75201210 under load, against
the 7.0 limit. All 30 event-log runs passed. The selected regression run passed
15 of 16 tests, with only iopg_results_ratio failing (write ratio 8.54509221).
Both prescribed temporary mutations failed their intended ratio assertions and
were restored.

An independent follow-up run passed both gates without source changes: write
ratios 4.88195321/6.28449047, read ratios 1.41448446/1.19589538, append ratio
2.09517161 and scan/append 0.385289267. This single observation does not satisfy
the required consecutive stability runs or supersede any recorded failure.

The measurement implementation matches the planned round order, warmup discard,
six-sample medians, dataset counts/types and complete reference round trips.
IO/core sources are unchanged from the archived measured commit ad98a848.
Archived large raw-write medians were 75–101 ms; the failing selected regression
measured 24.17 ms, with a library-write median of 206.50 ms. The calibration
difference remains unexplained. ResultsWriter::write_step also contains full
partition copies, whose optimization belongs to the excluded production path
io/src/vtkhdf_results.cpp. Architect review is required before changing that path
or the specified measurement contract; repeated runs cannot establish acceptance
by discarding these failures.

Review-fix validation restored the 7.0 limit and used the zero-based event
fixture with untimed value checks. The Release build passed. The selected
16-test regression group passed 15 tests with no skips; only iopg_results_ratio
failed. Write ratios were 4.58349980/7.89500662 and read ratios
1.53149507/1.14974224. The large library/raw write medians were 230.82/29.24 ms.
The event gate passed with append_ratio 2.06158532 and scan_over_append
0.357156138. These observations do not supersede the failed stability series.

The archived benchmark reuses one raw file with truncation and retains prior
library output between rounds; this gate uses fresh per-round paths and removes
round output outside timing. Both raw writers use the prescribed nine dataset
creates/writes/closes and final file close, without an extra explicit flush.
The effect of the different file lifecycles on calibration has not been isolated;
adding artificial reference work to reach the archived ratio is not a fix.
