# LS-B2 Q2 thin-layer benchmark

Implementation is **blocked at acceptance**, with three numerical selftests passing.
The small solver acceptance remains red. The prescribed tuned-GAMG configuration
fails inside PETSc before instrumentation is attached. The brief's stop condition
was applied; the full A/B/C research rounds have not been run. No threshold,
assertion, solver parameter, or optional-dependency requirement was relaxed.

## Reproduction

Use a Release build with MFEM configured for PETSc, and PETSc configured with hypre,
double precision, and logging. Set dependency locations through the environment.
On a shared build host, retain the build-slot wrappers at the front of PATH.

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

The test-first commit is `803197f28d72835a154dde71f6d63135450c9634`, based on
`fda5947de1359b0d5f4d30bf921691af5c86eaca`. Its Release build succeeded, and all
four functional acceptance tests failed against the stderr-only exit-1 stub.
The runner continued all eight missing-result children. That evidence remains in
history. This implementation replaces the stub without changing those tests.

Selftests use seed 20261127 and 100 random Q1 inputs against MFEM's independent
`PRefinementTransferOperator`, plus a trilinear reproduction check. The RBM check
uses uneliminated stiffness and all six rigid modes. Its 4×2, two-layer mapping
oracle checks every node against literal arrays `lo=[0,0,0,1,1]` and
`hi=[0,0,1,1,1]`. The thermal-load check independently integrates the RHS and
compares each component with the stiffness action on the analytical nodal field.
Transfer/reproduction thresholds are 1e-14; RBM/RHS thresholds are 1e-12.

## Implemented driver

The translation unit owns serial structured MFEM meshes, coordinate-derived Q1/Q2
DOF maps, order-7 stiffness/thermal-load assembly, six DIAG_ONE constraints with
analytical values, checked CSR copies, and optional BAIJ conversion. MFEM form and
matrix storage is released after the PETSc copy. Product helpers and interfaces
are unchanged.

The solver paths implement reference ND LU without shift and up to three
Richardson refinements, default GAMG, tuned GAMG t01/t05, BoomerAMG s05/s08, and
three-level p-MG Q2→Q1→column/layer aggregates with pbj/sj smoothers. Iterative
solves use CG, an unpreconditioned norm, zero initial guess, rtol=1e-12, atol=0,
and a total budget of 1000. Every completed solve is checked with an explicit
`b-Ax`; positive recursive convergence alone cannot pass. Residual-guard restarts
retain x and the remaining budget, with zero-progress/stagnation protection.
External PETSc solver options are cleared; only `-log_view` is retained.

Real Galerkin products are formed before p-MG wrapping. Forwarding operator and
transfer shells, smoother/coarse callbacks, and a forwarding residual callback
record solve operations. Transfer addition forwards PETSc's aliasing semantics.
GAMG level statistics use differences of PETSc `pc_mg_log` events in the `MG Apply`
stage; combined restriction/interpolation remains combined. Diagnostic runs
explicitly recompute residuals at every iteration and expose KSP configuration.

R1 uses the analytical polynomial; A's iterative R2 uses a separately factored
same-matrix LU and top-face plane-detrended PV. Verification and WU calibration
are outside setup/solve timers. WU is the median of 20 real-matrix multiplies
after three warmups. Phase counters exclude these operations. Current PETSc
memory usage is sampled at all six stages, and platform-specific `getrusage`
peak RSS includes auxiliary reference LU.

## 实测: acceptance and stop evidence

Measured on the shared Linux box with Release, serial MFEM, PETSc 3.26.1 with
hypre, and `OMP_NUM_THREADS=1`. Shared-host timing is observational, not a
three-repeat research median. Values below are from the final acceptance round.

Release build passed without compiler diagnostics. Final CTest: **3 passed,
1 failed** (`solve_ls_b2_small`), exit 8, 23.83 seconds. All eight small
children wrote valid records; six returned 0 and two returned 6.
Runner selfchecks: **10 passed**. clang-format 23.1.5 and whitespace checks pass.

| selftest | 实测 | threshold |
| --- | --- | --- |
| transfer, 100 random columns | max abs 1.77636e-15 | ≤1e-14 |
| trilinear reproduction | relative 1.55079e-16 | ≤1e-14 |
| six rigid modes | relative action 5.94955e-16 | ≤1e-12 |
| aggregate trial modes | max abs 2.22045e-16 | ≤1e-14 |
| layer mapping | all 75 Q1 nodes match | exact integers |
| thermal RHS x/y/z | 2.15181e-14 / 7.80204e-15 / 5.14926e-14 | ≤1e-12 each |

| small case/config | exit | iterations | restarts | true residual | R1 | R2 | PV difference |
| --- | --- | --- | --- | --- | --- | --- | --- |
| A lu | 0 | 1 | 0 | 1.04011207e-13 | 2.877717e-11 | null | null |
| A gamg | 0 | 149 | 0 | 7.58672628e-13 | 2.22971893e-11 | 6.75351505e-12 | 1.50151356e-11 |
| A gamg_tuned t01 | 6 | 0 | 0 | null | null | null | null |
| A boomeramg s08 | 0 | 53 | 0 | 2.66690671e-13 | 2.5594741e-11 | 3.89437535e-12 | 9.88319275e-12 |
| A pmg_colagg pbj | 0 | 36 | 0 | 9.89804048e-13 | 2.49204066e-11 | 4.46904193e-12 | 1.26521268e-11 |
| A pmg_colagg sj | 0 | 37 | 0 | 5.48903234e-13 | 2.33648328e-11 | 6.02627165e-12 | 1.45391906e-11 |
| A pmg_colagg pbj diagnostic | 0 | 36 | 0 | 9.89804048e-13 | 2.49204066e-11 | 4.46904193e-12 | 1.26521268e-11 |
| B pmg_colagg pbj | 6 | 1000 | 0 | 1.97572995e-07 | null | null | null |

All A small cases have 6,075 DOF; B has 5,859 DOF. A is 12×4, AR 3.3,
E ratio 1; B is 4×3, kz1, AR 167, alternating E ratio 47.

| case/config | n_dof | nnz | omega_inf | digits | setup s | solve s | WU s | WU/digit | setup WU | peak RSS MiB | operator complexity | energy error | HS estimate |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A lu | 6075 | 950677 | 3.69056528e-16 | 12.9829199 | 0.304800464 | 0.007605248 | 0.0016045955 | null | 189.954704 | 79.8203125 | null | 3.97717226e-12 | null |
| A gamg | 6075 | 950677 | 1.33486008e-15 | 12.1199456 | 0.110927524 | 0.650433894 | 0.000854887 | 62.7760205 | 129.756943 | 89.0546875 | 1.00719487 | 3.23851159e-12 | 0 |
| A gamg_tuned t01 | 6075 | 950677 | null | 0 | 0.25773887 | 1.7131e-05 | 0.001384137 | null | 186.209075 | 90.1953125 | 1.19407222 | 0 | null |
| A boomeramg s08 | 6075 | 950677 | 5.26722874e-16 | 12.5739922 | 0.250641557 | 2.32245242 | 0.001391405 | 132.745583 | 180.135587 | 207.851562 | null | 3.4065407e-12 | 0 |
| A pmg_colagg pbj | 6075 | 950677 | 1.43163414e-15 | 12.0044508 | 0.034847514 | 0.206980175 | 0.000702006 | 24.5609766 | 49.6399091 | 86.9492188 | 1.10979228 | 3.51659345e-12 | 0 |
| A pmg_colagg sj | 6075 | 950677 | 9.3238593e-16 | 12.2605042 | 0.036501434 | 0.367679661 | 0.00136472 | 21.9744351 | 26.7464637 | 86.2539062 | 1.10979228 | 3.15915142e-12 | 0 |
| A pmg_colagg pbj diagnostic | 6075 | 950677 | 1.43163414e-15 | 12.0044508 | null | null | null | null | null | 86.578125 | 1.10979228 | 3.51659345e-12 | 0 |
| B pmg_colagg pbj | 5859 | 898413 | 2.57252674e-10 | 6.70427242 | 0.027273194 | 3.33728652 | 0.0004016185 | null | 67.9082114 | 61.2070312 | 1.11995597 | 6.99973242e-06 | 1.31030329e-06 |

The A p-MG diagnostic measured minimum 9.89804048e-13, final-20 range [9.89804048e-13, 1.08464553e-06], theoretical estimate 1.43256242e-14, κ∞ estimate 4.98100665e+10, and κ-type bound 5.53215678e-06.

| A p-MG variant | iterations | WU/step | fine smoothing calls | coarse solves | coarse nnz | factor nnz | gate c |
| --- | --- | --- | --- | --- | --- | --- | --- |
| pbj | 36 | 8.19002873 | 72 | 36 | 48100 | 101500 | false |
| sj | 37 | 7.28155822 | 74 | 37 | 48100 | 101500 | false |

These one-shot small cases do not supply A robustness gates a②/a③.
Full three-gate success is 未测; the small test checks correctness, not the research gates.

Recorded MemAvailable at child launch ranged from 6177.52734 to 6484.53516 MiB.
Recorded load averages (1/5/15 minutes) ranged componentwise from [6.05615234375, 16.3779296875, 17.2998046875] to [6.3984375, 17.150390625, 17.5634765625].


The tuned-GAMG failure is already present immediately after `KSPSetUp` using
real AIJ matrices, before calling the wrapper installation routine:

```text
GAMG setup before wrapping: SUBPC_ERROR
PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT
```

The failing smoother is PBJacobi with block size 6 on a 588×588 GAMG coarse
operator (178,272 scalar nonzeros). The prescribed threshold is 0.01, aggressive
coarsening is 0, and smoothing is three-step Chebyshev. The outer KSP returns
`KSP_DIVERGED_PC_FAILED` (-11), zero iterations, and a nonfinite result; numerical
fields that cannot be represented are JSON null. This is evidence of failure in
the required dependency/configuration, not a claim that its underlying library
cause has been fully diagnosed. No shift, different block size, coarsening
parameter, smoother, or near-nullspace replacement was tried to bypass it.
Resolving the required configuration needs an architect/dependency decision.

The small B 4×3 kz1 p-MG pbj solve also exhausts the 1000-step budget. A separate
diagnostic on this same prescribed geometry found:

| metric | 实测 |
| --- | ---: |
| final true relative residual | 1.9757299533e-7 |
| minimum true relative residual over all iterates | 1.0116500410e-7 |
| final-20 minimum | 1.0339360717e-7 |
| final-20 maximum | 4.3987302743e-7 |
| roundoff-scale floor_theory | 1.7431502903e-14 |
| final omega_inf | 2.5725267404e-10 |

### 地板高于受保护门

The B diagnostic's observed minimum exceeds 1e-12. This is a measured minimum
within a finite iteration budget; it does not establish an irreducible numerical
floor, especially because its theoretical estimate is much smaller. Its κ-type
bound is null as required for B. 待首席整理选项、Zhiwei 裁定。The protected residual
criterion remains 1e-12, and the run is FAIL.

The p-MG setup warmup initially overwrote the shared smoother's nonzero-initial-
guess flag, causing post-smoothing to discard coarse corrections. The flag is
now saved/restored. Preliminary 539/534-step A pbj/sj values from before that fix
are superseded and are not used as final measurements.

## Decisions, deviations, and limitations

- Aggregation follows `(column_id, layer_lo)`, so a B kz1 column has its two-node
  aggregate at the bottom, followed by singleton aggregates. The contradictory
  sentence assigning the two-node aggregate to the top is not used.
- RHS component scaling uses `max(||f_c||inf, ||(Ku)_c||inf)`; an exactly zero
  scale falls back to the maximum whole-load component scale. This synthetic
  selftest has nonzero component scales and needs no tolerance change.
- The energy error is normalized by `sqrt(u_ex^T A u_ex)`, following the brief's
  comparison-definition section. The coefficient-based HS estimate reports
  the d=4 objective decrease for the delayed iterate k−4 in the final CG segment,
  using the same normalization; it is not an estimate at the returned iterate.
  Objective subtraction can lose its final digits and report zero.
- Raw `MatGetInfo.memory` is zero for these installed AIJ matrices and factors.
  It is preserved. The separate AIJ formula uses scalar nnz; the BAIJ formula
  divides reported scalar nnz by 9 before counting 3×3 blocks. The discrepancy
  exceeds 10%; zero API bytes cannot establish meaningful PC/factor storage.
  The existing runner's raw-byte slopes must not be interpreted as physical
  zero storage; a useful PC-memory fit remains unresolved.
- Six checkpoint names are `mesh_fes`, `mfem_assembled`, `petsc_copied`,
  `mfem_released`, `pc_setup`, and `solve`. Their bytes are PETSc current usage,
  separate from process peak RSS. Byte components use `{bytes, bytes_per_dof}`;
  `petsc_fine` also has `formula_bytes`.
- Work stopped on the required small acceptance failure. Full A/B/C, AIJ/BAIJ
  research comparison, three-repeat timing medians, robustness ratios, memory
  slopes, coarse-fill fits, and the full instrumented benchmark audit are 未测.
  Automatic malformed-driver checks are withheld by the runner while the small
  numerical round is failing. The runner's own ten checks pass.
- Existing solve regressions were not run: memory was below 4 GiB at initial
  inspection, followed by the prescribed acceptance stop. No full CTest suite
  was run. No numerical result from the unrun research schedules is claimed.

## Research schedules after blocker resolution

These commands are reproducible entry points, **not completed measurements**:

```sh
python3 tests/solve/perf/ls_b2/run_ls_b2.py \
  build-ls-b2/tests/solve/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2 --group-a
python3 tests/solve/perf/ls_b2/run_ls_b2.py \
  build-ls-b2/tests/solve/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2 --group-b
python3 tests/solve/perf/ls_b2/run_ls_b2.py \
  build-ls-b2/tests/solve/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2 --group-c
```

A schedules 128 timed/diagnostic children plus the prescribed BAIJ solve. B uses
four sizes, with mandatory GAMG and p-MG pbj and the specified A-based selection
rule; it adds one BAIJ run per size. C schedules three p-MG pbj runs. Fresh serial
children retain raw JSON/stdout/stderr, resource conditions, and exits under
`raw/`; `results.jsonl` and `table.md` retain all runs and aggregate reports.
Memory waiting checks available memory every 60 seconds for up to 30 minutes.
The monitor stops a round on a 600-second or 4096-MiB child limit.

Exits 0/5/6 with valid records are retained; 5 fails the round. Undefined exits or
missing JSON are missing results and fail the round. Exits 2/3/4 stop the round,
except BAIJ exit 2, labelled `实测：PETSc 不支持`. Small acceptance requires all
eight children to return 0 and pass all specified schema/numerical assertions.

## 推断 / inference

No research extrapolation is available after this stop. There is no complete
A sweep from which to decide three-gate success, no B slope, and no C coarse-fill
fit. The 3–5 KB/DOF and 7.7 KB/DOF comparisons and approximately 28-step budget
remain prior estimates, not measurements from this work. Scalar-Jacobi product
sufficiency cannot be decided from the small A runs alone.

Future B predictions at 1,163,709 and 2,289,879 DOF and C predictions at 3,185
columns must be labelled inference, subject to K1/E8 Mac measurement. The two
coarse-fill models are `a·N_c^p` and `a·N_c·log2(N_c)`.
For a future measured matrix-free WU′, the recorded-operation recalculation is
`solve_seconds′ = solve_seconds − fine_matmult_seconds + fine_matmult_calls·WU′`
and `E_solve′ = solve_seconds′/(WU′·digits)`. No WU′ is substituted here.
