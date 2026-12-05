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
and retains Points, Connectivity and all nine field vectors simultaneously.
Three children per size/mode provide minimum deltas and signed slopes. macOS RSS bytes
are converted to KiB. Warm timing samples alternate reference/new three times, extended
to five when both medians are below 0.002 seconds. Output includes the four JSON metrics
from the brief. There are no skip paths.

Ruling U-20261205-073 corrects the original benchmark's omission of mandatory
Connectivity. The independent payload growth is 14,632.5 KiB for Points+T+hex and
27,406.875 KiB for topology+all fields. M1 must be at most 16,384 KiB and 0.70×M2;
M2 must be at least 20,480 KiB. The timing median must not exceed the reference median.
Only these explicitly ruled efficiency assertions changed; all original accuracy
and topology assertions remain intact. Malformed dataset ranks, component counts,
and tuple counts also throw without leaking HDF5 objects.

Development evidence (Release, Linux):

- The existing failing-acceptance commit is preserved. With revised efficiency
  accounting and seven malformed-shape cases, the empty reader fails 36 checks.
- The first implementation deliberately reads every field and then filters.
  Correctness and boundary checks all pass; both M1 checks fail, as required:

```json
{"m1_slope_kib":27428,"m2_slope_kib":27392,"t_ref_s":0.016114125,"t_new_s":0.015421053}
```

External development logs retain the original test-first output, the revised red
run (`io-vtkhdf-subset-read-impl-red.txt`), and the naive run
(`io-vtkhdf-subset-read-naive-acceptance.txt`). Selective implementation follows in
its own commit.

Configure Release with `CHIPCAE_ENABLE_HDF5=ON` and build `chipcae_io` plus
`chipcae_autotest_tests_io_vtkhdf_subset_read_vtsr_subset_read`. Run:

```sh
ctest --test-dir build -j1 -R '^vtsr_subset_read$' --output-on-failure
```
