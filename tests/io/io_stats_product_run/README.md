# Product I/O statistics acceptance

`iosp_product_io_stats` runs the real product CLI and checks the frozen I20
`chipcae.io_stats/1.0` export after result finalization. The harness uses only
Python's standard library. All inputs are generated independently in a
`TemporaryDirectory`, with fresh input and output directories for each call;
cleanup runs on success and failure. No real case data is used.

The illustrative material has density 1 kg/m³, conductivity 1 W/(m K), E=2 Pa,
nu=0.2, and tangent CTE=0.01 K⁻¹ at reference temperature 300 K. The outline is
`[[0,0],[1,0],[1,.5],[.5,.5],[.5,1],[0,1]]`, thickness 1 m, on a 4×4 grid
with two thickness cells. Fixed zmin/zmax temperatures are 300/302 K and the
rigid constraint is `3-2-1`.

| Family | Thermal / mechanical solvers | Settings | Ranks |
| --- | --- | --- | --- |
| fem_vem | fvm.conduction / fem_vem.solid | VEM order 2, explicit gamg | 1, 2 |
| fvm | fvm.conduction / fvm.solid | gamg | 1, 2 |
| fem | fem.conduction / fem.solid | solver key omitted | 1, 2 |

Each of these six normal invocations must return zero and publish
`io_stats.json`. Before running any solver, the script verifies the frozen
checker's SHA256 is
`ddfc51ab349dd304cd716dba5b620dc44aa384accce2a86c9620423008e538a8`.
It calls that checker as a subprocess and requires exit zero and `OK`, covering
exactly eight keys, schema, integer fields, finite nonnegative numbers, and
last-step timing consistency. The fixture is read only.

Additional assertions require ranks to match the invocation, nonempty manifest
steps, step count equal to their length, and bytes exactly equal to manifest
size plus the sizes of its referenced step files. For two ranks, bytes must
also differ from twice that sum. RSS and write-step time must be positive;
there are no timing or memory performance thresholds. Recursive manifest keys
and string values must contain none of `io_stats`, `write_step_seconds`, or
`peak_rss_bytes`.

The exact regular-file set is `events.bin`, `manifest.json`, `stackup.json`,
`io_stats.json`, and `out/step-0.vtkhdf`; the exact directory set is `out`.
Hidden entries are included; symlinks, special entries, temporary export
residue, and all other artifacts fail.

Two more fem_vem invocations, at ranks 1 and 2, start with a nonempty
`io_stats.json.tmp/` directory containing sentinel file `x`. Export must fail
without changing solve success: exit zero, no published statistics, readable
manifest and step file, exactly one occurrence of
`chipcae-solve: warning: io_stats.json export failed: ` in combined output,
and the regular sentinel file's original bytes preserved. This checks that
only rank zero reports the collective export failure.

Serial calls run directly; parallel calls use the supplied launcher with
`-n 2`. Each solve has a 60 s timeout; timeout diagnostics identify a suspected
asymmetric collective hang. Failures include family, rank count, command,
stdout, and stderr. All eight calls are attempted and failures are aggregated.
Each call prints one JSON record with `family`, `np`, `rc`, `wall_s`,
`bytes_written`, and `sum_files`; absent exported bytes are null. These are
measurements, not thresholds. CTest retains its 300 s overall timeout, which
can expire before eight individual timeouts on a pathological run.

Configure a Release build with tests, MPI, parallel HDF5, JSONCONS, and a
PETSc-enabled MFEM backend, then run:

```sh
ninja -C <build> -j2 chipcae_test_product_cli chipcae-solve \
  chipcae_write_results iose_tool iowt_write_timing_tests
ctest --test-dir <build> -N -R '^(iosp_product_io_stats|iotmc_thermo_mech_chain|solve_product_cli|vtkhdf_results_serial)$|^iose_|^iowt_'
ctest --test-dir <build> -j1 --output-on-failure -R '^(iosp_product_io_stats|iotmc_thermo_mech_chain|solve_product_cli|vtkhdf_results_serial)$|^iose_|^iowt_'
```

Expect 13 registered tests, including `iose_mpi_2`. The existing chain test
also needs h5py and numpy. Direct invocation in the MPI runtime environment:
`python test_io_stats_product_run.py <product-cli> <mpiexec> <frozen-checker>`.
CTest sets OPENBLAS_NUM_THREADS=1 and OMP_NUM_THREADS=1 and supplies the
repository's MPI singleton isolation.

In the test-first pass, the new test must fail specifically because statistics
are missing, while `iotmc_thermo_mech_chain` must fail its exact artifact set.
After implementation, validate three independent temporary mutations: omit the
fem_vem export (family-specific missing-file failure), print export errors on
every rank (two warnings at np=2), and double expected bytes in a test copy
(byte equality failure). Restore exact original bytes after every mutation,
rebuild changed C++, and rerun the restored selection. These product mutations
belong to the implementation pass; the test-first pass changes no product code.

`iosp_product_io_stats` and `iotmc_thermo_mech_chain` are currently outside
the main CI allowlist. The latter is enrolled by the separate
infra-ci-whitelist-thermo-mech card; enrolling iosp requires another `.github/`
card. Local evidence does not imply CI enrollment or complete N20 acceptance.
