# LS-B2 Q2 thin-layer acceptance

This commit is the test-first pass. The driver prints `not implemented` to stderr,
writes no JSON, and returns 1 for every invocation. No numerical solver, assembly,
transfer, or preconditioner is implemented. Product behavior is unchanged.

## Reproduce the red phase

Configure a Release build with the existing optional numerical dependencies.
`MFEM_DIR` must identify an MFEM installation with PETSc, including hypre. Supply
the installed dependency prefixes through `CMAKE_PREFIX_PATH` as usual.

```sh
cmake -S . -B build-ls-b2 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_JSONCONS=ON \
  -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_MPI=ON \
  -DCHIPCAE_ENABLE_HDF5=ON -DMFEM_DIR="$MFEM_DIR" \
  -DCMAKE_PREFIX_PATH="$CMAKE_PREFIX_PATH"
cmake --build build-ls-b2 -j2 --target chipcae_ls_b2_q2
ctest --test-dir build-ls-b2 -R '^solve_ls_b2_' --output-on-failure
python3 tests/solve/perf/ls_b2/run_ls_b2.py --test-runner
```

The three direct selftests must fail with exit 1 and `not implemented`. The small
runner must launch all eight prescribed children, retain their stderr, record
each as `缺失`, write `results.jsonl` and `table.md` in the build tree's
`tests/solve/ls_b2_small` directory, and return 1. No skip or expected-failure
mechanism is used. All four CTests have timeout 300 seconds and label `numerical`.

The small run checks LU, GAMG, tuned GAMG t01, BoomerAMG s08, p-MG pbj, and p-MG sj
on the synthetic A 12×4, AR 3.3, E ratio 1 geometry; one p-MG pbj diagnostic; and
one B 4×3 kz1 p-MG pbj solve. Passing requires every child to return 0, correctness
and convergence to be true, true relative residual ≤1e-12, R1 ≤1e-6, and applicable
R2 and detrended top-face PV differences ≤1e-6. The diagnostic minimum must be
finite and positive. The runner rejects missing JSON keys, incorrect nulls,
missing memory checkpoints, incorrect level sources, fewer or more than three
p-MG levels, insufficient smoother/coarse counts, and factor nnz below coarse nnz.

After a successful small numerical round, the same runner also exercises malformed
driver arguments: missing/duplicate/unknown options, wrong method/variant pairs,
case sensitivity, invalid sizes/ranges, nonfinite AR, A-only parameters on B,
B LU, and an unwritable JSON destination. Each must return 2, describe the error
on stderr, and create no JSON. These checks are withheld during the stub round
so its eight missing numerical results remain the specified failure signal.

`--test-runner` exercises complete synthetic JSON records and mutations of residual,
correctness, schema, memory, instrumentation and floor fields; exit-code handling;
the prescribed schedules; cross-case robustness and B selection; timing medians;
known linear-fit points; and real subprocess handling of eight missing results.
It does not claim any numerical feature passes.

## Numerical selftest obligations for the implementation pass

The stub deliberately leaves these tests red. Implement them inside the new driver
without changing the registered commands or the thresholds:

- `--selftest transfer`: at least 100 random inputs using seed 20261127; compare
  P21 with MFEM `PRefinementTransferOperator`, maximum absolute difference ≤1e-14;
  reproduce a trilinear field with relative error ≤1e-14.
- `--selftest rbm`: all six rigid modes satisfy
  `||K r||inf / (||K||inf ||r||inf) ≤ 1e-12` before elimination. Every aggregate's
  trial modes are reproduced to ≤1e-14. On the 4×2, two-layer, two-elements-per-layer
  Q1 mesh, compare every node against literal per-column arrays
  `lo=[0,0,0,1,1]`, `hi=[0,0,1,1,1]`.
- `--selftest lineartemp-rhs`: independently assemble the thermal RHS on 4×2,
  AR 3.3 and compare each component with uneliminated `K Ih(u_ex)` at 1e-12.
  A zero-component normalization convention remains to be stated in that pass.

The lower-layer ownership rule controls aggregation. The brief's sentence assigning
the two-node kz1 aggregate to the top conflicts with this formal rule; this test-first
pass adds no implementation choice for that contradiction.

## Runner output and measurement commands

```sh
python3 tests/solve/perf/ls_b2/run_ls_b2.py \
  build-ls-b2/tests/solve/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2 --group-a
python3 tests/solve/perf/ls_b2/run_ls_b2.py \
  build-ls-b2/tests/solve/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2 --group-b
python3 tests/solve/perf/ls_b2/run_ls_b2.py \
  build-ls-b2/tests/solve/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2 --group-c
```

These are commands for the implementation pass; A/B/C have not been measured in
this test-first pass. Each child runs in a fresh single process with
`OMP_NUM_THREADS=1`. Raw JSON, stdout and stderr live under `raw/`. `results.jsonl`
retains the schedule, exit status, resource conditions and validated result;
`table.md` contains timing medians, first-run iterations and repeatability,
correctness, gates, floors, memory, per-level operations and fits. Repeating a
round replaces only that round's records; A remains available for B selection.
The three timed repetitions retain their own raw metrics; the summary takes each
timing's median independently. Iteration robustness uses the first repetition.

A schedules 128 timed/diagnostic children plus the prescribed BAIJ p-MG child.
B uses four sizes, with GAMG and p-MG pbj always present and other configurations
selected only from validated A AR 167, E ratio 1 results passing all three gates.
Without A records, B reports that only mandatory configurations are selected.
B adds one BAIJ p-MG child per size for paired matrix-byte/WU measurements. C runs
the three prescribed sizes once each. No A/B/C research run is a CTest.

Driver exits 0/5/6 with valid JSON are recorded and continued. Undefined exits or
missing JSON are recorded as missing and cause final exit 1. Exits 2/3/4 stop the
round with runner exit 1, except BAIJ exit 2, recorded as `实测：PETSc 不支持`.
Exit 5 fails the round; nonconvergence is retained as a research result, while
the small acceptance requires all eight solves to succeed. The monitor stops
the entire round at 600 seconds or 4096 MiB per child. Memory waiting uses the
previous measured peak scaled by DOF ×1.2 plus 4096 MiB, with 60-second checks for
at most 30 minutes (runner exit 2). Linux and macOS have separate memory readers.

The brief fixes memory component names but leaves leaf layouts unspecified. This
test fixture uses `{bytes, bytes_per_dof}` for each non-null memory component;
`petsc_fine` additionally requires `formula_bytes`. Checkpoints, all in PETSc
current-usage bytes, are `mesh_fes`, `mfem_assembled`, `petsc_copied`,
`mfem_released`, `pc_setup`, and `solve`. They remain separate from process peak
RSS. Peak RSS includes the reference LU if the child allocates one. Raw zero
`MatGetInfo.memory` values remain zero, alongside the separate formula estimate;
the table flags differences above 10%. No positive factor-byte estimate is
fabricated from a zero API result. PC byte fits use reported layer/interpolation/
factor totals, or the PC-setup checkpoint increment when those are unavailable.

Robustness gates a②/a③ apply only to the complete A sweep by method and variant;
B/C lack those sweeps and show N/A. Correctness is required before gate evaluation.
LU participates in correctness checks and remains outside the three research
gates. No thresholds are inferred from benchmark outputs.

## Measurements and inferences

实测: numerical results, A/B/C gate decisions, conditioning floors and memory
slopes are **未测** because the driver is deliberately unimplemented. The test-first
evidence is the successful Release compilation and four functional CTest failures;
the task log records the actual command output. No full regression suite or
research run is part of this pass.

推断 / inference: no numerical extrapolation has been made. When B measurements
exist, the runner fits RSS, matrix and PC bytes as `c0+c1·DOF` and labels predictions
at 1,163,709 and 2,289,879 DOF as inference, subject to K1/E8 Mac measurement. The
3–5 KB/DOF and 7.7 KB/DOF figures are comparison estimates only. C fits both
`a·N_c^p` and `a·N_c·log2(N_c)`, with inference at 3,185 columns, alongside the
2.2–8.1e8 estimated factor-nnz range. Neither fit changes a gate.

For a future measured matrix-free WU′, the required recalculation is
`solve_seconds′ = solve_seconds − fine_matmult_seconds + fine_matmult_calls·WU′`
and `E_solve′ = solve_seconds′/(WU′·digits)`. No WU′ is substituted here. The
approximately 28-step budget remains an estimate. Whether scalar Jacobi suffices
requires the pbj/sj measurements and their reported gates; it is unmeasured here.
