`vtsc_cut_read` covers selective cut-polyhedron reads using synthetic ResultsWriter
fixtures at N=0, 4, 12800 and 51200. It is registered only with HDF5 enabled
(tierA, timeout 240 seconds). Release checks throw instead of relying on assert.

The test checks every coordinate and field value against independent formulas
(absolute tolerance 1e-15), every topology index exactly, all selection variants,
empty cuts, hex isolation, actual dataset enumeration and malformed metadata,
counts, topology and field shapes. Successful and failing reads must preserve
file_sha256 digest/byte count and return HDF5 objects exactly to baseline.
Each of the nine fields is also deleted independently: requesting it must name
it in the error, while enumerating and reading the remaining fields still work.
Cut Type checks include missing, integer, rank-one, variable-length and truncated
attributes, with valid hex headers so construction must still succeed.
Wide integer Types cover valid 42, negative values, signed/unsigned overflow and
values such as 298 that must never wrap to 42. Minimum signed references are
also rejected in the middle of each point/face reference array.

The parent alone writes fixtures. Double posix_spawn starts clean RSS children;
all returned arrays survive the second RSS sample. Each size/mode uses the
minimum of three samples, with signed N1-N0 slopes in KiB (including macOS unit
conversion). The reference retains seven topology members and all nine fields,
validated against the same independent formulas before measurements.

Frozen gates: M1 <= 26624 KiB, M2 >= 29250 KiB, M1 <= 0.80*M2 and
median(new) <= median(reference). Warm-cache timing alternates three samples
per mode, extended to five if both medians are below 0.002 seconds. Each timed
sample uses the same fresh-process isolation as RSS measurement. The child times
only the read (including ResultsReader construction), retains its result through
the clock and RSS samples, and reports the elapsed seconds. Spawn and teardown
are excluded. This prevents one path's allocations/frees from biasing the other
path's heap reuse and page faults. The parent still alternates reference/new on
the warm file cache; the reference reads all seven topology members and nine
fields. One JSON
line emits m1_slope_kib, m2_slope_kib, t_ref_s and t_new_s.

Run in a Release HDF5 build:

```sh
ninja -C build-cut-on -j2 chipcae_autotest_tests_io_vtkhdf_subset_read_cut_vtsc_cut_read
ctest --test-dir build-cut-on -j1 --output-on-failure -R '^vtsc_cut_read$'
```

The acceptance tests were committed first with empty reader stubs. The eager
implementation milestone passed accuracy, enumeration and boundary checks while
failing both M1 gates (and T1). The final implementation opens only requested
field datasets after validating topology, releasing the temporary byte Types array
before reading fields. Integer Types outside the byte range saturate to values
other than 42 and are rejected; wide integer datasets containing 42 remain valid.
Reference validation reduces unsigned sign bits for both bounds before throwing,
allowing SIMD scans while still checking every point/face reference. Large point/face payloads are read before smaller topology
arrays to reduce heap fragmentation. All acceptance assertions and thresholds
remain unchanged.
