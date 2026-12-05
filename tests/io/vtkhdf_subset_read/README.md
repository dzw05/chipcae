# VTKHDF subset reader acceptance

`vtsr_subset_read` is registered with HDF5 enabled, under `tierA`, with a 240-second
timeout. It is not registered with HDF5 disabled. Checks throw exceptions and remain
active in Release builds.

Fixtures use `ResultsWriter` and the registered `schema/examples/fcbga_demo.stack.json`.
Only temporary synthetic files are created; RAII removes them after success or failure.
The two grids are 40×40×32 and 80×80×32. Every default field is populated explicitly.
Expected topology and field values are computed independently from point/cell numbers.
Floating comparisons use absolute tolerance 1e-10 plus relative tolerance 5.5e-6.

Coverage includes T-only, U+layer, empty selection, all fields, individual fields,
duplicate requests, exact field order, actual dataset enumeration and unsigned-byte
sorting, file SHA-256 preservation, missing fields, invalid constructor paths/root/type,
missing hex, T-selected writer output, empty sibling blocks, distinct steps, and repeated
success/error calls with HDF5 open-object counts.

The benchmark launches itself with `posix_spawn` and reaps each child with `waitpid`.
A lightweight dispatch process launches each measured child from a fresh address space,
so fixture generation's inherited RSS high-water mark cannot mask the measured read.
The parent generates fixtures. Each fresh child measures before construction and retains
all returned vectors through the second RSS sample. The reference uses public HDF5 APIs
and retains Points plus all nine field vectors simultaneously, excluding Connectivity.
Three children per size/mode provide minimum deltas and signed slopes. macOS RSS bytes
are converted to KiB. Warm timing samples alternate reference/new three times, extended
to five when both medians are below 0.002 seconds. Output includes the four JSON metrics
from the brief. M2 must be at least 8192 KiB; M1 must be at most 8192 KiB and 0.45×M2;
the new median must not exceed the reference median. There are no skip paths.

The original M1 accounting remains unresolved: the required Points+T+hex payload grows
by 14,632.5 KiB between the grids, while the baseline benchmark omitted hex connectivity.
This test preserves the specified thresholds and complete topology assertions. A ruling
is needed before interpreting an eventual correct reader's M1 result; no topology may be
silently omitted and no threshold is relaxed here.

The TEST-FIRST acceptance is committed; the reader definitions remain empty linkage
stubs, with no HDF5 reads or validation. Correctness and boundary assertions fail.
The implementation pass stopped at plan item 1: no topology-accounting ruling was found
in the supplied rulings. The frozen I6 1.2 contract does not resolve this benchmark issue.
The naive-reader/selective-reader commits await that ruling; assertions remain unchanged.

The required payload difference is independently determined by the two grid sizes:
161,040 additional points times 32 bytes for xyz plus T, and 153,600 additional hexes
times 64 bytes for eight int64 indices. This totals 14,983,680 bytes (14,632.5 KiB),
before allocation or HDF5 overhead. RSS deltas depend on the measurement environment;
this payload calculation is not a measured RSS result. The unchanged reference's measured
slope is 17,792 KiB, yielding a relative M1 limit of 8,006.4 KiB.

An architect ruling is required on how mandatory connectivity is charged to M1 and
whether the reference workload or efficiency criteria must change. The implementer
cannot omit required topology or alter benchmark assertions without that ruling.

Configure Release with `CHIPCAE_ENABLE_HDF5=ON` and build `chipcae_io` plus
`chipcae_autotest_tests_io_vtkhdf_subset_read_vtsr_subset_read`. Run:

```sh
ctest --test-dir build -j1 -R '^vtsr_subset_read$' --output-on-failure
```
