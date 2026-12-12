# Product thermal-to-mechanical chain acceptance

`iotmc_thermo_mech_chain` exercises the product CLI from synthetic JSON inputs
through FVM conduction, FEM/VEM mechanics, VTKHDF publication, and manifest
finalization. It catches lost thermal loading (including all-zero displacement),
incorrect published fields or summaries, extra run artifacts, and rank-dependent
results. It uses only the standard library, h5py, and numpy; inputs and outputs
live in a TemporaryDirectory that is cleaned on both success and failure.

The matrix is geometry A/B × temperature U/Z × VEM order 1/2 × ranks 1/2:
16 separate invocations with fresh output directories and a 60 s timeout each.
A is an L-shaped prism whose reentrant corner lies on the grid, with volume
0.75 m³ and no cut cells. B is a convex clipped prism with volume 0.92 m³ and
at least one cut cell. Both use a 4×4 background grid and two thickness cells.
All material properties are illustrative synthetic data.

## Contract references and review limits

The versioned results reference is frozen I6 `i6-result-subset/1.2`
(`handoff/rulings/i6-result-subset-1.2.md` in the project contract registry).
Its §1 inherits the manifest and partition rules from
`i6-result-subset/1.0` (`handoff/rulings/i6-result-subset.md`), without
changing `schema_version = "chipcae.results/1.0"`. The test checks this
schema version before reading summaries and partition metadata. The repository
schema is [`manifest-1.schema.json`](../../../schema/manifest-1.schema.json).
These checks cover selected I6 properties; they do not certify full compliance.

| Assertion | Basis and compatibility |
| --- | --- |
| Required summary names | I6 1.0 §§2.1 and 3.1, inherited by 1.2: require `T_max`, `warpage_pv`, and `U_mag_max`, comparing by name without ordering. Additional names are accepted; the reader filters them before validating required values. Missing, duplicate required, or nonfinite required values fail. |
| Two-rank `partitions.per_step == [2]` | I6 1.0 §4.1, inherited by 1.2: one communicator size per published step. This fixture publishes one step using `MPI_COMM_WORLD` with two ranks. The O1 results contract in [`io/README.md`](../../../io/README.md#o1-results-contract) also states that the partition count is the communicator size. |
| Exact run-directory contents | Required by this card's brief, comparison rule 8. No versioned I6 guarantee of this exact whitelist was found. This remains an unresolved review item pending a lead-approved brief change or an architect-approved contract. |
| Solver names and stage tokens in event bytes | Required by this card's brief, comparison rule 7. The event-log v1 framing contract does not freeze these payload strings. This remains an unresolved review item pending a lead-approved brief change or an architect-approved event protocol. |

The artifact and token assertions remain intact because the current brief
explicitly requires them and prohibits removing assertions. Their presence
does not establish a new versioned output or event contract.

## Independent expectations

With reference temperature R=300 K, D=3 K, G=2 K/m, and alpha=0.01 K⁻¹,
the insulated-side conduction solutions are:

| Load | Temperature | Stress-free displacement, up to rigid motion |
| --- | --- | --- |
| U: xmin at R+D | R+D | alpha D (x,y,z) |
| Z: zmin at R, zmax at R+G | R+Gz | alpha G (xz,yz,(z²−x²−y²)/2) |

The symmetric displacement gradients equal alpha (T−R) times the identity,
so these are stress-free free-expansion solutions for E=2 Pa, nu=0.2. A
six-column least-squares fit removes three translations and three infinitesimal
rotations from the displacement error; its rank must be six.

The absolute doors are 3.03e-6 K for temperature, 2e-8 m for each displacement
component, and 2e-11 m³ for total volume. The temperature door follows the FVM
relative residual tolerance 1e-8 times the boundary temperature scale 303 K.
The displacement and volume doors match `solve_product_cli`; comparisons use
no relative tolerance. The gated linear fields lie in both discrete spaces;
the quadratic field lies in Hex27 and order-2 VEM. Geometry B/Z/order-1 has
only its finite rigid-fit residual recorded, since order-1 cut-cell VEM cannot
exactly reproduce a quadratic displacement. All other checks, including its
temperature and rank consistency, still apply.

VTKHDF blocks are explicitly `VTKHDF/hex` and `VTKHDF/cut`. Partition counts
slice their concatenated arrays; each partition has its own zero-based offsets
and local connectivity. Required datasets, shapes, lengths, finite values, and
nonempty total point data are checked. Empty cut arrays for A remain required.
Coordinates rounded to 12 decimals define duplicate keys. All duplicate values
must agree within their doors before retaining the first representative; ranks
1 and 2 must have identical key sets and matching T/U without rigid removal.

`T_max` is a cell-temperature summary: for Z, the expectation uses the largest
hex centroid z, computed from partition-local geometry and connectivity.
For Z groups with a displacement door, the expected `warpage_pv` comes from
analytic top-vertex w after an equal-weight least-squares plane removal.
An input-only calculation of both sampling sets gives PV=0.005 m for these
specific geometries: A has 21 unique exported top vertices and 65 mechanical
top point DOFs; B/order-2 has 26 and 80, respectively. Their fitted planes
differ, but their PV values agree. This equivalence is specific to the selected
geometry and field; it does not establish a general reconstruction of the
summary from exported vertices. U has zero analytic warpage. `U_mag_max` must
be finite and positive; its value depends on the rigid constraints.

Event bytes must contain both physics names, FVM_ENERGY, VEM_LINEAR, and
end_reached. A recursive directory scan includes hidden entries and rejects
symlinks and special entries. Exactly five regular files and one directory
are allowed: `events.bin`, `manifest.json`, `stackup.json`,
`io_stats.json` at the run root, `out/step-0.vtkhdf`, and directory `out`.
This establishes the artifact set inside the run directory. The memory handoff
itself is supported by the product code path passing `thermal` to the mechanical
solver by reference.

## Running and evidence

Configure a Release build with tests, MPI, parallel HDF5, JSONCONS, and a
PETSc-enabled MFEM backend. The existing repository configuration also requires
a PieceUnion main reference. Build the product CLI and the existing regression
targets, then verify registration and run only the acceptance selection:

```sh
cmake --build <build> --parallel 2 --target \
  chipcae_test_product_cli chipcae_write_results s2_cut_minimal \
  chipcae_autotest_tests_io_results_crash_atomicity_iorca_eventlog_kill \
  chipcae_autotest_tests_io_results_crash_atomicity_iorca_results_kill
ctest --test-dir <build> -N -R '^(iotmc_thermo_mech_chain|solve_product_cli|vtkhdf_results_serial|cut_results_serial)$|^iorca_'
ctest --test-dir <build> -j1 --output-on-failure -R '^(iotmc_thermo_mech_chain|solve_product_cli|vtkhdf_results_serial|cut_results_serial)$|^iorca_'
```

The `iorca_` selection includes both crash tests, so both executables above
must be built before running it.

The script can also be invoked as
`python test_thermo_mech_chain.py <product-cli> <mpiexec>` in the MPI runtime
environment. Missing arguments, executables, or Python dependencies fail with
exit 1. CTest supplies the repository's MPI singleton isolation and sets
OPENBLAS_NUM_THREADS=1 and OMP_NUM_THREADS=1. Its timeout is 300 s.

On success, each invocation prints its elapsed wall time, followed by one JSON
line with `runs`, `cut_cells_geomB`, `hex_cells_geomA`, `max_T_err`,
`max_U_err_gated`, `k1_cut_quadratic_residual`, `max_np_diff_U`,
`wall_seconds_total`, and `wall_seconds_per_run_max`. Cell counts are summed
over the corresponding geometry's eight invocations. Residuals and differences
are maxima. Timing is recorded without a performance threshold.

After baseline success, validate the assertions with three temporary, uncommitted
mutations, restoring the exact original bytes after each: replace the U analytic
displacement with zero; add 1e-3 K to the analytic point temperature; remove
events.bin from the expected artifact set. Each must exit 1 at its corresponding
assertion. Preserve command lines, full failure output, and restored byte hashes
with the local acceptance log. If an unmodified baseline assertion fails, retain
it and report BLOCKED for the responsible module; this test card changes no
product behavior and does not relax a door.

Local Release validation on 2026-12-11 registered and passed all six tests in
the selection above, with no skipped tests. All 16 chain invocations passed.
Measured maxima were 3.2847310649231076e-8 K for point temperature error,
8.183196547106246e-11 m for gated displacement residual, and
1.307285469112629e-10 m for displacement differences between ranks 1 and 2.
The informational B/Z/order-1 residual was 0.0012195127596564704 m.
These measurements are evidence, not expected values or new thresholds.
The unmodified product already passes this coverage; no product implementation
change is needed for this test-only card.
All three mutations exited 1 at their intended assertions after successful
product invocations. Each restoration matched the original script bytes and
SHA256; the restored script was then rerun successfully.

The baseline for this card is main `520c9b5b23c6dd642634f0fde40a17d0d2b40831`.
This test is currently outside the main CI allowlist. Running it in CI requires
a separate `.github/` card; this local evidence does not close all of N21.
