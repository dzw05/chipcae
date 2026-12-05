# LS-B2 Q2 thin-layer benchmark

## Current result: stopped on whole-column R1 (2026-12-05)

**实测：acceptance remains red; do not merge as a completed brief.** The revised
small schedule calls the merged `colgmg_highar` component with its unchanged
default options after running the original B `pbj` case. The obsolete four-level
dependency has been removed; its former variant is rejected as unknown.
`pbj`/`sj` retain their three-level Q2→Q1→column×layer transfers and smoothers.
The whole-column arm is a separate two-level family operating directly on Q2.

The whole-column B case reaches the protected true-residual gate in 18 iterations,
but **R1=2.755189413543061e-6 > 1e-6**. The driver returns 5 with
`converged:true`, `correct:false`, `gate_role:"gate"`. The component and driver's
independent double `MatMult` residuals are bitwise equal:
`7.2490123487783774e-13`. Its `omega_inf=2.0536568689716497e-15` is recorded,
not used to replace either gate. This triggers the brief's explicit correctness
stop condition: stop this round, retain JSON/stderr, and report to M3-LS.
Whether the R1 measurement convention may change requires an M3-LS ruling;
changing an acceptance criterion requires Zhiwei. No component option, tolerance,
mesh, temperature field, RHS, constraint, or reference was changed after this result.
The measurement does not establish the cause of the R1 error.

B `pmg_colagg pbj` is **只记录、不作门** under Zhiwei's 2026-12-05 08:39
approval. It really ran all 1000 iterations and returned 6, with
`gate_role:"record_only"`; its nonconvergence is not a reason for small to fail.
All JSON keys, memory keys, three wrapped levels, fine smoothing/coarse solves,
and factor-nnz assertions remain required. The whole-column arm and all other
required small cases retain the 1e-12 true-residual and 1e-6 R1/R2 gates.

### 实测: current small results

Release, PETSc 3.26.1, one fresh process per child, `OMP_NUM_THREADS=1`.
These are one-shot observations, not three-repeat research medians.
`t01l1` is a measurement variant: **实测，根因待确认**.
PETSc 3.26.1 GAMG 单结点聚合零列缺陷未修复。

| run | exit | converged | iterations | reason | true residual | R1 | gate_role | peak RSS MiB | E_count |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A lu | 0 | true | 1 | 2 | 1.0401120674909946e-13 | 2.877717004084507e-11 | gate | 77.77734375 | null |
| A gamg | 0 | true | 149 | 2 | 7.586726280822087e-13 | 2.22971893474008e-11 | gate | 87.0390625 | null |
| A gamg_tuned t01l1（实测，根因待确认） | 0 | true | 80 | 2 | 8.747414478299653e-13 | 2.368812217086584e-11 | gate | 87.95703125 | null |
| A boomeramg s08 | 0 | true | 53 | 2 | 2.6669067146884895e-13 | 2.5594740973098528e-11 | gate | 205.97265625 | null |
| A pmg_colagg pbj | 0 | true | 36 | 2 | 9.89804048166697e-13 | 2.4920406647346088e-11 | gate | 84.90234375 | null |
| A pmg_colagg sj | 0 | true | 37 | 2 | 5.489032344701598e-13 | 2.3364832795797433e-11 | gate | 84.4375 | null |
| A pmg_colagg pbj floor | 0 | true | 36 | 2 | 9.89804048166697e-13 | 2.4920406647346088e-11 | null | 85.234375 | null |
| B pmg_colagg pbj（只记录、不作门） | 6 | false | 1000 | -3 | 1.9757299532673489e-07 | null | record_only | 59.3125 | null |
| B pmg_colagg colgmg_highar | 5 | true | 18 | 2 | 7.249012348778377e-13 | 2.755189413543061e-06 | gate | 59.26953125 | 11.332552449170441 |
| A gamg_tuned t01 (historical 2026-11-27) | 6 | false | 0 | -11 | null | null | historical | 90.1953125 | null |

The historical t01 row is not part of today's nine-run small schedule. Its JSON
SHA-256 is `eb5b2725ea3db433b83f7b682ba50e0a70dbfc8217ae9c058a523d1097efdd77`.
Its exact error is `PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT`.
The full A-group t01 row remains 未测. Measurement variants do not repair singleton
zero columns; archival of the earlier root-cause evidence by M3-LS is still pending.

### Whole-column structure and reported metrics

The driver creates Q2-node arrays in MFEM node order, with column ids
`i+(2*nx+1)*j`, actual Q2 coordinates, and the six original 3-2-1 essential DOFs.
It calls only `solve_colgmg_highar`, with default Chebyshev degree 2 and maximum
3 restarts. No Q1 transfer or column×layer prolongator enters this arm.

| source / assertion | 实测 |
| --- | --- |
| level_stats_source / levels coarse→fine | ksp_totalits / 321, 5859 rows |
| coarse_columns / coarse_n | 63 / 321 (=5*63+6) |
| fine smooth_calls / coarse_solve_calls | 36 / 18 |
| coarse nnz / LU factor nnz | 21179 / 25179 |
| restarts | 0 (budget ≤3) |
| operator complexity | 1.023573790673109 |
| floor_theory (component convention) | 1.7384480416156896e-14 |
| setup / solve seconds | 0.030794213 / 0.084920812 |
| WU seconds / WU per digit | 0.000653134 / 10.710336958888503 |
| setup WU / peak RSS MiB | 47.14838455814579 / 59.26953125 |
| E_count (component; not an LS-B2 gate) | 11.332552449170441 |

The E_count≤15 criterion belongs to the highar-alt brief. LS-B2's three research
gates use iterations, RSS and E_solve; despite this row's raw gate flags being
true, **correctness fails, so the research total is FAIL**. The small test checks
correctness and protected convergence, independently of research efficiency.
There is no full robustness sweep or method-selection conclusion from this run.

Timing, omega, theoretical floor, peak RSS and coarse factor counts come from the
component record. The driver recomputes true residual and R1. Public PETSc APIs
provide the factor bytes and level matrix sizes/nnz. Fine `smooth_calls` is the
smoother's total iterations divided by 2; coarse calls are its PREONLY total
iterations. Unavailable level timings and MatMult counters remain null. A first
outer pre-solve callback samples `memory.rss_checkpoints.pc_setup` after component
setup; it does not reconfigure the component. `MatGetInfo.memory` reports zero
for installed PETSc matrices/factors, while the fine AIJ formula is 10804396 B
(1844.068271036013 B/DOF). The >10% discrepancy is retained, not interpreted as
physical zero storage.

### Verification and stop disposition

Release target build: exit 0. CTest
`-R '^solve_ls_b2_(selftest_.*|small)$'`: **3 passed, 1 failed**, 44.56 s;
small failed in 42.98 s solely because of whole-column R1. All seven A records
passed schema, true residual, R1 and applicable R2/PV checks. B pbj passed record
integrity while remaining unconverged. All 38 malformed CLI cases passed,
including obsolete-variant rejection and the new arm's A/BAIJ/diagnostic restrictions.
Runner selfchecks: 17/17; diagnostic analyzer selfchecks: 4/4. The build emitted
an existing redundant-move warning in `vem_prism_hybrid.cpp`; the benchmark had
no compiler diagnostics.

At child launches, one-minute load ranged 6.69580078125–6.9970703125 and
MemAvailable 6714.46875–7975.7265625 MiB. These are host observations, not a timing
normalization. No child exceeded the 600 s / 4096 MiB runtime limits.

The independent GAMG diagnostic CTest was **not run in this round**, because the
explicit R1 stop condition had fired. Full E1–E4, A/B/C research schedules,
AIJ/BAIJ comparisons, memory slopes, coarse-fill fits and extrapolations remain
未测; no rerun or parameter search followed the structural red result. Historical
observations below are preserved as such and do not replace these missing runs.
No product file was edited; no push, rebase or new failing-acceptance commit was made.

## Reproduction

Use a Release build with MFEM configured for PETSc, and PETSc configured with hypre,
double precision, and logging. Set dependency locations through the environment.
On a shared build host, retain the build-slot wrappers at the front of PATH.

```sh
cmake -S . -B build-ls-b2 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_JSONCONS=ON \
  -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_MPI=ON \
  -DCHIPCAE_ENABLE_HDF5=ON -DMFEM_DIR="$MFEM_DIR" \
  -DCMAKE_PREFIX_PATH="$CMAKE_PREFIX_PATH" \
  -DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE="$CHIPCAE_REGION_UNION_MAIN_EXECUTABLE" \
  -DCHIPCAE_REGION_UNION_COMPARISON_BASE="$CHIPCAE_REGION_UNION_COMPARISON_BASE"
cmake --build build-ls-b2 -j2 --target chipcae_ls_b2_q2
ctest --test-dir build-ls-b2 -R '^solve_ls_b2_' --output-on-failure
python3 tests/solve/perf/ls_b2/run_ls_b2.py --test-runner
python3 tests/solve/perf/ls_b2/diag_gamg.py --test-analysis
```

The test-first commit is `803197f28d72835a154dde71f6d63135450c9634`, based on
`fda5947de1359b0d5f4d30bf921691af5c86eaca`. Its Release build succeeded, and all
four functional acceptance tests failed against the stderr-only exit-1 stub.
The runner continued all eight missing-result children. That evidence remains in
history. The resume adds the fifth diagnostic registration directly on top of
the implementation; it does not rewrite history or restore a stub. The revised
small schedule replaces t01 with t01l1 as explicitly required by the brief.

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
Richardson refinements, default GAMG, tuned GAMG t01/t05, the measurement variants
t01l1/t05l1 (实测，根因待确认), BoomerAMG s05/s08, and
three-level p-MG Q2→Q1→column/layer aggregates with pbj/sj smoothers. Iterative
solves use CG, an unpreconditioned norm, zero initial guess, rtol=1e-12, atol=0,
and a total budget of 1000. Every completed solve is checked with an explicit
`b-Ax`; positive recursive convergence alone cannot pass. Residual-guard restarts
retain x and the remaining budget, with zero-progress/stagnation protection.
External PETSc solver options are cleared; only `-log_view` is retained.

The l1 measurement variants use exactly the prescribed threshold, no aggressive
coarsening, three Chebyshev steps, `jacobi rowl1`, the default row-l1 scale 1.0,
and `pc_gamg_use_sa_esteig false`. They retain the original interpolation and
coarse operators. They are measurement variants and do not repair zero columns.
`d2j/d2s/d3a/d3m` require `--diag-gamg`; the benchmark runner rejects them in its
run schedules before launching a child.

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

## 实测: historical acceptance and stop evidence (before the revision)

Measured on the shared Linux box with Release, serial MFEM, PETSc 3.26.1 with
hypre, and `OMP_NUM_THREADS=1`. Shared-host timing is observational, not a
three-repeat research median. Values below are from the original acceptance round.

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

The t01 small record is the historical 2026-11-27 13:29 measurement, SHA-256
`eb5b2725ea3db433b83f7b682ba50e0a70dbfc8217ae9c058a523d1097efdd77`.
Its exact error is
`PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT`;
exit 6, `converged:false`, reason −11, iterations 0, peak RSS 90.1953125 MiB.
It remains a red row in the small results above. The full A t01 row is 未测
until the prescribed full A round runs; historical small data does not replace it.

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

## Historical decisions, deviations, and limitations (2026-11-27)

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
  The revised runner also executes malformed-driver checks when a numerical
  small result fails, so those independent checks remain observable.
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

A schedules 160 timed/diagnostic children plus the prescribed BAIJ solve. B uses
four sizes, with mandatory GAMG and p-MG pbj and the specified A-based selection
rule; it adds one BAIJ run per size. C schedules three p-MG pbj runs. Fresh serial
children retain raw JSON/stdout/stderr, resource conditions, and exits under
`raw/`; `results.jsonl` and `table.md` retain all runs and aggregate reports.
Memory waiting checks available memory every 60 seconds for up to 30 minutes.
The monitor stops a round on a 600-second or 4096-MiB child limit.

Exits 0/5/6 with valid records are retained; 5 fails the round. Undefined exits or
missing JSON are missing results and fail the round. Exits 2/3/4 stop the round,
except BAIJ exit 2, labelled `实测：PETSc 不支持`. Small acceptance requires all
nine children to return 0 and pass all specified schema/numerical assertions.

The fifth CTest runs the two diagnostic variants and the prior zero-column
identities. Run the full E1–E4 diagnosis separately (it includes E2J/E2S/E3A/E3M
and both l1 measurement variants):

```sh
python3 tests/solve/perf/ls_b2/diag_gamg.py \
  build-ls-b2/tests/solve/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2_diag --check
python3 tests/solve/perf/ls_b2/diag_gamg.py \
  build-ls-b2/tests/solve/chipcae_ls_b2_q2 --out build-ls-b2/ls_b2_diag_full
```

Diagnostics wait for load average ≤6 and MemAvailable ≥2 GiB. A child exceeding
1024 MiB or 600 seconds stops the diagnostic round. `--diag-gamg` adds only
exports: P0/P/A binary viewers, each real level Pmat, geometry/DOFs, and PETSc
info (PETSc appends `.0` to `info.log`). It does not change solver options;
timings and per-level solve counters are null. The analyzer uses only the Python
standard library and retains raw matrices and JSON. Its small-direction weights
are normalized squared interpolation provenance, with singleton/pinned classes
allowed to overlap. Local B_a rank uses Jacobi eigenvalues of its Gram matrix
and a disclosed 1e-14 relative eigenvalue cutoff; this diagnostic cutoff does
not set an acceptance gate.

Viewer syntax adjustment: P0/P use `binary:<file>::append`, after truncating the
two files once at startup. PETSc 3.26.1 creates and destroys a fresh viewer for
each `MatViewFromOptions`; its default write mode would overwrite prior levels.
Explicit append realizes the brief's required sequence of exported matrices and
changes no solver parameter. The analyzer rejects incomplete level sequences.

PC setup failure with zero iterates has no measured floor: floor fields remain
null, and the runner retains that negative result. Other floor diagnostics still
require finite positive minima. Repeated nullable timing metrics stay null.
Nonfinite solutions also have null energy error; the revised driver prevents
`max(0, NaN)` from turning unavailable data into a reported zero.
The aggregate three-gate result stays N/A when a required robustness sweep is
unavailable; passing the available subset cannot produce an overall PASS.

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

<!-- revised-small:begin -->
## Historical 实测: revised small acceptance (2026-11-27)

Release, PETSc 3.26.1, OMP_NUM_THREADS=1. Eight fresh children; exits `[0,0,0,0,0,0,0,6]`. All records pass schema checks. All seven A children pass the protected residual and correctness checks. The unchanged B pbj child exhausts 1000 iterations (reason −3). Small remains **FAIL**; no assertion or budget changed. The t01l1 result is a measurement variant: **实测，根因待确认**; it does not repair zero columns.

The first attempt timed out at 300 seconds while waiting for memory after four successful children. The retry completed in 104.70 seconds, including waiting. These are one-shot observations on a shared host, not three-repeat medians. All 33 malformed CLI cases passed.

| case/config | exit | n_dof | nnz | iterations | restarts | true_rel_residual | omega_inf | digits | setup_seconds | solve_seconds | wu_seconds | wu_per_digit | setup_wu | peak_rss_mib | operator_complexity | energy_err_exact | energy_err_hs_estimate | r1_max_rel_err | r2_max_rel_diff | r2_pv_rel_diff |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A lu  | 0 | 6075 | 950677 | 1 | 0 | 1.0401121e-13 | 3.6905653e-16 | 12.98292 | 0.4119052 | 0.008318703 | 0.0016115335 | N/A | 255.59829 | 78.894531 | N/A | 3.9771723e-12 | N/A | 2.877717e-11 | N/A | N/A |
| A gamg  | 0 | 6075 | 950677 | 149 | 0 | 7.5867263e-13 | 1.3348601e-15 | 12.119946 | 0.1968215 | 0.76962699 | 0.0005711875 | 111.17341 | 344.58299 | 88.292969 | 1.0071949 | 3.2385116e-12 | 0 | 2.2297189e-11 | 6.753515e-12 | 1.5015136e-11 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | 0 | 6075 | 950677 | 80 | 0 | 8.7474145e-13 | 1.0943085e-15 | 12.05812 | 0.38574278 | 0.75416421 | 0.000688297 | 90.867887 | 560.43072 | 88.800781 | 1.1940722 | 3.4636387e-12 | 0 | 2.3688122e-11 | 5.4091832e-12 | 1.3443792e-11 |
| A boomeramg s08 | 0 | 6075 | 950677 | 53 | 0 | 2.6669067e-13 | 5.2672287e-16 | 12.573992 | 0.25739595 | 2.2119591 | 0.001655601 | 106.25472 | 155.46979 | 206.89844 | N/A | 3.4065407e-12 | 0 | 2.5594741e-11 | 3.8943754e-12 | 9.8831927e-12 |
| A pmg_colagg pbj | 0 | 6075 | 950677 | 36 | 0 | 9.8980405e-13 | 1.4316341e-15 | 12.004451 | 0.031499974 | 0.20577236 | 0.000607499 | 28.216242 | 51.851894 | 85.667969 | 1.1097923 | 3.5165935e-12 | 0 | 2.4920407e-11 | 4.4690419e-12 | 1.2652127e-11 |
| A pmg_colagg sj | 0 | 6075 | 950677 | 37 | 0 | 5.4890323e-13 | 9.3238593e-16 | 12.260504 | 0.029241074 | 0.21322676 | 0.000757442 | 22.96064 | 38.605034 | 85.5625 | 1.1097923 | 3.1591514e-12 | 0 | 2.3364833e-11 | 6.0262717e-12 | 1.4539191e-11 |
| A pmg_colagg pbj floor diagnostic | 0 | 6075 | 950677 | 36 | 0 | 9.8980405e-13 | 1.4316341e-15 | 12.004451 | N/A | N/A | N/A | N/A | N/A | 86.089844 | 1.1097923 | 3.5165935e-12 | 0 | 2.4920407e-11 | 4.4690419e-12 | 1.2652127e-11 |
| B pmg_colagg pbj | 6 | 5859 | 898413 | 1000 | 0 | 1.97573e-07 | 2.5725267e-10 | 6.7042724 | 0.040431965 | 7.3734615 | 0.000480049 | N/A | 84.224662 | 60.449219 | 1.119956 | 6.9997324e-06 | 1.3103033e-06 | N/A | N/A | N/A |

The t01l1 hierarchy is 6075/588/78/12 (fine to coarse), with operator complexity 1.1940722243201425, bitwise equal to historical t01. The original t01 negative row remains in the historical table, with its exact error and SHA-256. Full A t01 remains 未测.

### 实测: revised floor and operation counts

| case/config | floor_measured_min | floor_last20_min | floor_last20_max | x_iterate_max_norm_inf | floor_theory | floor_kappa_bound | kappa_inf_est |
| --- | --- | --- | --- | --- | --- | --- | --- |
| A pmg_colagg pbj floor diagnostic | 9.8980405e-13 | 9.8980405e-13 | 1.0846455e-06 | 0.0027510585 | 1.4325624e-14 | 5.5321568e-06 | 4.9810066e+10 |

| case/config | coarse_solve_calls | coarse_solve_seconds | interp_calls | interp_restrict_calls | interp_restrict_seconds | interp_seconds | level | n_rows | nnz | residual_calls | residual_seconds | restrict_calls | restrict_seconds | smooth_calls | smooth_matmult_calls | smooth_seconds |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A gamg  | 149 | 0.001741387 | N/A | N/A | N/A | N/A | 0 | 12 | 144 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| A gamg  | N/A | N/A | N/A | 298 | 0.000623902 | N/A | 1 | 96 | 6696 | 149 | 0.000779066 | N/A | N/A | 298 | N/A | 0.012193139 |
| A gamg  | N/A | N/A | N/A | 298 | 0.019183873 | N/A | 2 | 6075 | 950677 | 149 | 0.14300003 | N/A | N/A | 298 | N/A | 0.43982598 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | 80 | 0.00100123 | N/A | N/A | N/A | N/A | 0 | 12 | 144 | 0 | 0 | N/A | N/A | 0 | N/A | 0 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | N/A | N/A | N/A | 160 | 0.000257644 | N/A | 1 | 78 | 6084 | 80 | 0.000544129 | N/A | N/A | 160 | N/A | 0.004000641 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | N/A | N/A | N/A | 160 | 0.002573604 | N/A | 2 | 588 | 178272 | 80 | 0.007033541 | N/A | N/A | 160 | N/A | 0.046254689 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | N/A | N/A | N/A | 160 | 0.022847359 | N/A | 3 | 6075 | 950677 | 80 | 0.091955803 | N/A | N/A | 160 | N/A | 0.48351454 |
| A pmg_colagg pbj | 36 | 0.004502533 | N/A | N/A | N/A | N/A | 0 | 650 | 48100 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| A pmg_colagg pbj | N/A | N/A | 36 | N/A | N/A | 5.9365e-05 | 1 | 975 | 56277 | 36 | 0.000879748 | 36 | 9.1762e-05 | 72 | 180 | 0.005616825 |
| A pmg_colagg pbj | N/A | N/A | 36 | N/A | N/A | 0.000431184 | 2 | 6075 | 950677 | 36 | 0.026725853 | 36 | 0.000617397 | 72 | 180 | 0.13892008 |
| A pmg_colagg sj | 37 | 0.005391348 | N/A | N/A | N/A | N/A | 0 | 650 | 48100 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| A pmg_colagg sj | N/A | N/A | 37 | N/A | N/A | 5.4924e-05 | 1 | 975 | 56277 | 37 | 0.001007876 | 37 | 7.9731e-05 | 74 | 185 | 0.005548906 |
| A pmg_colagg sj | N/A | N/A | 37 | N/A | N/A | 0.000385554 | 2 | 6075 | 950677 | 37 | 0.028358593 | 37 | 0.000615382 | 74 | 185 | 0.14256793 |
| B pmg_colagg pbj | 1001 | 0.19735968 | N/A | N/A | N/A | N/A | 0 | 940 | 53950 | 0 | 0 | N/A | N/A | 0 | 0 | 0 |
| B pmg_colagg pbj | N/A | N/A | 1001 | N/A | N/A | 0.001496403 | 1 | 960 | 53820 | 1001 | 0.056342742 | 1001 | 0.002440391 | 2002 | 5005 | 0.29946971 |
| B pmg_colagg pbj | N/A | N/A | 1001 | N/A | N/A | 0.011676528 | 2 | 5859 | 898413 | 1001 | 0.96120166 | 1001 | 0.019175639 | 2002 | 5005 | 4.8285696 |

| case/config | outer_matmult_calls | outer_matmult_seconds | fine_matmult_calls | fine_matmult_seconds |
| --- | --- | --- | --- | --- |
| A lu  | N/A | N/A | N/A | N/A |
| A gamg  | 149 | 0.14797131 | 745 | 0.7205303 |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | 90 | 0.10717139 | 570 | 0.65890376 |
| A boomeramg s08 | 53 | 0.098280584 | 53 | 0.098280584 |
| A pmg_colagg pbj | 36 | 0.026602829 | 252 | 0.18898021 |
| A pmg_colagg sj | 37 | 0.027986818 | 259 | 0.19632341 |
| A pmg_colagg pbj floor diagnostic | N/A | N/A | N/A | N/A |
| B pmg_colagg pbj | 1000 | 0.96029739 | 7006 | 6.6523286 |

### 实测: revised memory

MatGetInfo raw bytes are zero; formula storage is separate. These raw zeros do not establish zero physical PC storage. Peak RSS includes independent reference LU.

| case/config | component | bytes and bytes/DOF (formula/checkpoints separate) |
| --- | --- | --- |
| A lu  | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A lu  | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A lu  | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A lu  | pc_interp | null |
| A lu  | pc_levels | null |
| A lu  | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A lu  | rss_checkpoints | {"mesh_fes": 31006720, "mfem_assembled": 44093440, "mfem_released": 45088768, "pc_setup": 83316736, "petsc_copied": 56434688, "solve": 83316736} |
| A gamg  | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A gamg  | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A gamg  | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg  | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg  | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg  | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A gamg  | rss_checkpoints | {"mesh_fes": 31289344, "mfem_assembled": 44449792, "mfem_released": 45441024, "pc_setup": 56078336, "petsc_copied": 56786944, "solve": 56078336} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | rss_checkpoints | {"mesh_fes": 31031296, "mfem_assembled": 44109824, "mfem_released": 45101056, "pc_setup": 55902208, "petsc_copied": 56446976, "solve": 56045568} |
| A boomeramg s08 | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A boomeramg s08 | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A boomeramg s08 | pc_coarse_factor | null |
| A boomeramg s08 | pc_interp | null |
| A boomeramg s08 | pc_levels | null |
| A boomeramg s08 | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A boomeramg s08 | rss_checkpoints | {"mesh_fes": 31027200, "mfem_assembled": 44105728, "mfem_released": 45096960, "pc_setup": 183865344, "petsc_copied": 56442880, "solve": 183869440} |
| A pmg_colagg pbj | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A pmg_colagg pbj | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A pmg_colagg pbj | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A pmg_colagg pbj | rss_checkpoints | {"mesh_fes": 31035392, "mfem_assembled": 44113920, "mfem_released": 45105152, "pc_setup": 52686848, "petsc_copied": 56451072, "solve": 52686848} |
| A pmg_colagg sj | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A pmg_colagg sj | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A pmg_colagg sj | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg sj | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg sj | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg sj | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A pmg_colagg sj | rss_checkpoints | {"mesh_fes": 30978048, "mfem_assembled": 44060672, "mfem_released": 45035520, "pc_setup": 52416512, "petsc_copied": 56397824, "solve": 52416512} |
| A pmg_colagg pbj floor diagnostic | krylov | {"bytes": 291600, "bytes_per_dof": 48} |
| A pmg_colagg pbj floor diagnostic | mfem_sparse | {"bytes": 11432428, "bytes_per_dof": 1881.8811522633746} |
| A pmg_colagg pbj floor diagnostic | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj floor diagnostic | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj floor diagnostic | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| A pmg_colagg pbj floor diagnostic | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 11432428} |
| A pmg_colagg pbj floor diagnostic | rss_checkpoints | {"mesh_fes": 31043584, "mfem_assembled": 44118016, "mfem_released": 45101056, "pc_setup": 52682752, "petsc_copied": 56455168, "solve": 52813824} |
| B pmg_colagg pbj | krylov | {"bytes": 281232, "bytes_per_dof": 48} |
| B pmg_colagg pbj | mfem_sparse | {"bytes": 10804396, "bytes_per_dof": 1844.068271036013} |
| B pmg_colagg pbj | pc_coarse_factor | {"bytes": 0, "bytes_per_dof": 0} |
| B pmg_colagg pbj | pc_interp | {"bytes": 0, "bytes_per_dof": 0} |
| B pmg_colagg pbj | pc_levels | {"bytes": 0, "bytes_per_dof": 0} |
| B pmg_colagg pbj | petsc_fine | {"bytes": 0, "bytes_per_dof": 0, "formula_bytes": 10804396} |
| B pmg_colagg pbj | rss_checkpoints | {"mesh_fes": 31088640, "mfem_assembled": 44396544, "mfem_released": 45383680, "pc_setup": 52846592, "petsc_copied": 56107008, "solve": 52846592} |

### 实测: launch conditions

| case/config | MemAvailable MiB at launch | load averages at launch |
| --- | --- | --- |
| A lu  | 5642.5938 | [20.48583984375, 15.30810546875, 14.7978515625] |
| A gamg  | 5435.8555 | [19.80615234375, 15.2529296875, 14.78271484375] |
| A gamg_tuned t01l1 [实测，根因待确认；测量变体] | 4598.8477 | [19.6611328125, 15.298828125, 14.80029296875] |
| A boomeramg s08 | 5471.6836 | [11.43212890625, 13.73583984375, 14.29345703125] |
| A pmg_colagg pbj | 5327.4648 | [10.9169921875, 13.59033203125, 14.2431640625] |
| A pmg_colagg sj | 5304.8984 | [10.84326171875, 13.5302734375, 14.22021484375] |
| A pmg_colagg pbj floor diagnostic | 5342.5859 | [10.84326171875, 13.5302734375, 14.22021484375] |
| B pmg_colagg pbj | 5301.7383 | [10.455078125, 13.40478515625, 14.17578125] |
<!-- revised-small:end -->

<!-- revised-gamg:begin -->
## Historical GAMG 零主元诊断 (2026-11-27)

实测；t01l1/t05l1：测量变体（l1-Jacobi，不修复单结点聚合零列）；实测，根因待确认。
PETSc 3.26.1 GAMG 单结点聚合零列缺陷未修复。

diagnostic load/memory wait exceeded 30 minutes; report M3-LS
Stopped round: E3A/E3M/E4/L1/L5 未测. Full A/B/C research schedules 未测 after this resource stop. E1 four interpretations are true; E2J/E2S match their prior predictions. M3-LS archival is pending; all l1 measurement results retain 实测，根因待确认.

| case | exit | layer rows fine→coarse | OC | reason | iterations | peak MiB | histogram | zero columns | E1 interpretations | error |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| E1 | 6 | [6075, 588, 78, 12] | 1.1940722 | -11 | 0 | 90.144531 | {1: 11, 2: 8, 3: 2, 4: 4, 6: 7, 7: 4, 8: 9, 9: 2, 10: 1, 11: 2, 12: 2, 14: 3, 15: 1, 17: 2, 18: 1, 19: 2, 20: 1, 23: 2, 24: 3, 25: 1, 27: 2, 28: 1, 30: 1, 33: 1, 34: 1, 35: 3, 37: 1, 39: 1, 41: 1, 42: 2, 43: 3, 44: 1, 49: 1, 51: 1, 52: 1, 53: 1, 58: 1, 64: 1, 65: 1, 67: 1, 73: 1, 74: 1, 91: 1, 94: 1} | 33 | [True, True, True, True] | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |
| E2J | 0 | [6075, 588, 78, 12] | 1.1940722 | 2 | 68 | 90.042969 | {1: 11, 2: 8, 3: 2, 4: 4, 6: 7, 7: 4, 8: 9, 9: 2, 10: 1, 11: 2, 12: 2, 14: 3, 15: 1, 17: 2, 18: 1, 19: 2, 20: 1, 23: 2, 24: 3, 25: 1, 27: 2, 28: 1, 30: 1, 33: 1, 34: 1, 35: 3, 37: 1, 39: 1, 41: 1, 42: 2, 43: 3, 44: 1, 49: 1, 51: 1, 52: 1, 53: 1, 58: 1, 64: 1, 65: 1, 67: 1, 73: 1, 74: 1, 91: 1, 94: 1} | 33 | [True, True, False, True] | N/A |
| E2S | 6 | [6075, 588, 78, 12] | 1.1940722 | -11 | 0 | 90.847656 | {1: 11, 2: 8, 3: 2, 4: 4, 6: 7, 7: 4, 8: 9, 9: 2, 10: 1, 11: 2, 12: 2, 14: 3, 15: 1, 17: 2, 18: 1, 19: 2, 20: 1, 23: 2, 24: 3, 25: 1, 27: 2, 28: 1, 30: 1, 33: 1, 34: 1, 35: 3, 37: 1, 39: 1, 41: 1, 42: 2, 43: 3, 44: 1, 49: 1, 51: 1, 52: 1, 53: 1, 58: 1, 64: 1, 65: 1, 67: 1, 73: 1, 74: 1, 91: 1, 94: 1} | 33 | [True, True, False, True] | PETSc preconditioner setup failed; level=2 PCFailedReason=FACTOR_NUMERIC_ZEROPIVOT |

### E1

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 11 | 0 | 11 | 0 |
| 2 | 8 | 0 | 8 | 0 |
| 3 | 2 | 0 | 1 | 0 |
| 4 | 4 | 0 | 0 | 0 |
| 6 | 7 | 0 | 0 | 0 |
| 7 | 4 | 0 | 0 | 0 |
| 8 | 9 | 0 | 0 | 0 |
| 9 | 2 | 0 | 0 | 0 |
| 10 | 1 | 0 | 0 | 0 |
| 11 | 2 | 0 | 0 | 0 |
| 12 | 2 | 0 | 0 | 0 |
| 14 | 3 | 0 | 0 | 0 |
| 15 | 1 | 0 | 0 | 0 |
| 17 | 2 | 0 | 0 | 0 |
| 18 | 1 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 3 | 0 | 0 | 1 |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 2 | 0 | 0 | 0 |
| 28 | 1 | 0 | 0 | 1 |
| 30 | 1 | 0 | 0 | 0 |
| 33 | 1 | 0 | 0 | 0 |
| 34 | 1 | 0 | 0 | 0 |
| 35 | 3 | 0 | 0 | 0 |
| 37 | 1 | 0 | 0 | 0 |
| 39 | 1 | 0 | 0 | 0 |
| 41 | 1 | 0 | 0 | 0 |
| 42 | 2 | 0 | 0 | 0 |
| 43 | 3 | 0 | 0 | 0 |
| 44 | 1 | 0 | 0 | 0 |
| 49 | 1 | 0 | 0 | 0 |
| 51 | 1 | 0 | 0 | 0 |
| 52 | 1 | 0 | 0 | 0 |
| 53 | 1 | 0 | 0 | 0 |
| 58 | 1 | 0 | 0 | 0 |
| 64 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 67 | 1 | 0 | 0 | 0 |
| 73 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 0 |
| 91 | 1 | 0 | 0 | 0 |
| 94 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 24 | PASS | 6 | [] | [] |
| 18 | 28 | PASS | 6 | [] | [] |
| 26 | 1 | FAIL | 3 | [] | [] |
| 27 | 1 | FAIL | 3 | [] | [] |
| 30 | 1 | FAIL | 3 | [] | [] |
| 31 | 1 | FAIL | 3 | [] | [] |
| 59 | 3 | FAIL | 5 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 74 | 2 | FAIL | 5 | [] | [] |
| 75 | 1 | FAIL | 3 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 1 | FAIL | 3 | [] | [] |
| 79 | 2 | FAIL | 5 | [] | [] |
| 80 | 1 | FAIL | 3 | [] | [] |
| 84 | 1 | FAIL | 3 | [] | [] |
| 86 | 2 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 1 | FAIL | 3 | [] | [] |
| 94 | 1 | FAIL | 3 | [] | [] |
| 95 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 26 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 27 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 30 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 31 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 75 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 78 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 80 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 84 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 90 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 94 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51451.67720861318, 93909.35594141897, 144794.56241106137, 279554.23258453695, 513563.3356780942, 975147.2414736658, 3425330.273208989, 4710980.312396489, 5324063.451006219, 6485068.862178198, 8923330.483372513, 12739906.858584808, 16697597.398176698, 19513002.926665526, 26895493.525262713, 27964112.604614772, 28895682.09513979, 31882850.57768875, 32511925.56643726, 34901849.65197497, 35764464.31626831, 38754892.167770304, 39787811.53596969, 40608868.951289915, 42239507.84836916, 42798372.674193636, 44142086.8788181, 44985379.93421046, 47447544.23520918, 48897729.66661766, 50460047.59507284, 52399834.08589166, 53969688.84037659, 54624301.42033889, 55715967.95429888, 56818420.58651869, 57496131.136554204, 59950006.74663716, 62408947.318101004, 63559877.00740373, 65043280.72955314, 65745484.82417437, 68337720.35652459, 68687878.49007224, 71574378.58859645, 72906087.15655117, 73089227.30175616, 74276980.68276611, 76149036.61234654, 78025041.39562917, 80954345.3200243, 83664671.80024146, 84414279.74991463, 86101299.33162266, 88426942.9459869, 90894794.54575321, 92532722.73542672, 93691706.68833116, 96380575.21880803, 97861274.12627986, 102938119.04681829, 106017318.93907093, 107595546.34707843, 120220160.26126394, 124077345.56316102, 127402846.12913562, 129586165.35765763, 130328233.05989943, 139836499.28292927, 140712662.24072105, 145520876.82784113, 151304077.69508296, 162347246.31884667, 168833337.79894564, 179783514.28600648, 183617055.68996063, 204491705.7794369, 370511075.4827732]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52318.662857332325, 99629.61082689212, 161826.77571329504, 283505.0078985552, 633048.3610424118, 728245.5004845074, 972021.0376706264, 3756241.60834799, 4261796.251455404, 4339820.095969596, 8357399.500243394, 10283557.314422134]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {'3': 11}; Zero pivot lines (11):
```text
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
[0] <sys> PetscKernel_A_gets_inverse_A_6(): Zero pivot, row 3
```

Conditions: `[{"time": 1795763416.8936656, "available_bytes": 1755795456, "load_average": [8.55810546875, 9.490234375, 13.37451171875]}, {"time": 1795763478.0735424, "available_bytes": 1210929152, "load_average": [17.84130859375, 11.25, 13.6953125]}, {"time": 1795763538.4249628, "available_bytes": 3202711552, "load_average": [24.7255859375, 15.546875, 15.0888671875]}, {"time": 1795763598.4314315, "available_bytes": 2726072320, "load_average": [19.4912109375, 16.05224609375, 15.31201171875]}, {"time": 1795763658.4328296, "available_bytes": 2028883968, "load_average": [12.79150390625, 14.7861328125, 14.923828125]}, {"time": 1795763718.4347656, "available_bytes": 2296475648, "load_average": [9.48583984375, 13.43603515625, 14.4462890625]}, {"time": 1795763778.4355295, "available_bytes": 3371798528, "load_average": [7.9013671875, 12.2255859375, 13.96240234375]}, {"time": 1795763838.4361339, "available_bytes": 4287275008, "load_average": [7.0947265625, 11.197265625, 13.49755859375]}, {"time": 1795763898.4368145, "available_bytes": 3889491968, "load_average": [24.23046875, 15.7197265625, 14.92041015625]}, {"time": 1795763958.4378138, "available_bytes": 6185902080, "load_average": [13.95361328125, 14.361328125, 14.5048828125]}, {"time": 1795764018.438573, "available_bytes": 7374172160, "load_average": [9.53515625, 13.0048828125, 14.02734375]}, {"time": 1795764078.439091, "available_bytes": 6507532288, "load_average": [7.05419921875, 11.64013671875, 13.4912109375]}, {"time": 1795764138.4395397, "available_bytes": 5737521152, "load_average": [6.35595703125, 10.6103515625, 13.01953125]}, {"time": 1795764198.4399474, "available_bytes": 7385362432, "load_average": [6.99853515625, 10.0625, 12.681640625]}, {"time": 1795764258.4404702, "available_bytes": 6714294272, "load_average": [6.595703125, 9.31005859375, 12.25244140625]}, {"time": 1795764318.441011, "available_bytes": 7137652736, "load_average": [5.91259765625, 8.6513671875, 11.841796875]}]`

### E2J

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 11 | 0 | 11 | 0 |
| 2 | 8 | 0 | 8 | 0 |
| 3 | 2 | 0 | 1 | 0 |
| 4 | 4 | 0 | 0 | 0 |
| 6 | 7 | 0 | 0 | 0 |
| 7 | 4 | 0 | 0 | 0 |
| 8 | 9 | 0 | 0 | 0 |
| 9 | 2 | 0 | 0 | 0 |
| 10 | 1 | 0 | 0 | 0 |
| 11 | 2 | 0 | 0 | 0 |
| 12 | 2 | 0 | 0 | 0 |
| 14 | 3 | 0 | 0 | 0 |
| 15 | 1 | 0 | 0 | 0 |
| 17 | 2 | 0 | 0 | 0 |
| 18 | 1 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 3 | 0 | 0 | 1 |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 2 | 0 | 0 | 0 |
| 28 | 1 | 0 | 0 | 1 |
| 30 | 1 | 0 | 0 | 0 |
| 33 | 1 | 0 | 0 | 0 |
| 34 | 1 | 0 | 0 | 0 |
| 35 | 3 | 0 | 0 | 0 |
| 37 | 1 | 0 | 0 | 0 |
| 39 | 1 | 0 | 0 | 0 |
| 41 | 1 | 0 | 0 | 0 |
| 42 | 2 | 0 | 0 | 0 |
| 43 | 3 | 0 | 0 | 0 |
| 44 | 1 | 0 | 0 | 0 |
| 49 | 1 | 0 | 0 | 0 |
| 51 | 1 | 0 | 0 | 0 |
| 52 | 1 | 0 | 0 | 0 |
| 53 | 1 | 0 | 0 | 0 |
| 58 | 1 | 0 | 0 | 0 |
| 64 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 67 | 1 | 0 | 0 | 0 |
| 73 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 0 |
| 91 | 1 | 0 | 0 | 0 |
| 94 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 24 | PASS | 6 | [] | [] |
| 18 | 28 | PASS | 6 | [] | [] |
| 26 | 1 | FAIL | 3 | [] | [] |
| 27 | 1 | FAIL | 3 | [] | [] |
| 30 | 1 | FAIL | 3 | [] | [] |
| 31 | 1 | FAIL | 3 | [] | [] |
| 59 | 3 | FAIL | 5 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 74 | 2 | FAIL | 5 | [] | [] |
| 75 | 1 | FAIL | 3 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 1 | FAIL | 3 | [] | [] |
| 79 | 2 | FAIL | 5 | [] | [] |
| 80 | 1 | FAIL | 3 | [] | [] |
| 84 | 1 | FAIL | 3 | [] | [] |
| 86 | 2 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 1 | FAIL | 3 | [] | [] |
| 94 | 1 | FAIL | 3 | [] | [] |
| 95 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 26 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 27 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 30 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 31 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 75 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 78 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 80 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 84 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 90 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 94 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51451.67720861318, 93909.35594141897, 144794.56241106137, 279554.23258453695, 513563.3356780942, 975147.2414736658, 3425330.273208989, 4710980.312396489, 5324063.451006219, 6485068.862178198, 8923330.483372513, 12739906.858584808, 16697597.398176698, 19513002.926665526, 26895493.525262713, 27964112.604614772, 28895682.09513979, 31882850.57768875, 32511925.56643726, 34901849.65197497, 35764464.31626831, 38754892.167770304, 39787811.53596969, 40608868.951289915, 42239507.84836916, 42798372.674193636, 44142086.8788181, 44985379.93421046, 47447544.23520918, 48897729.66661766, 50460047.59507284, 52399834.08589166, 53969688.84037659, 54624301.42033889, 55715967.95429888, 56818420.58651869, 57496131.136554204, 59950006.74663716, 62408947.318101004, 63559877.00740373, 65043280.72955314, 65745484.82417437, 68337720.35652459, 68687878.49007224, 71574378.58859645, 72906087.15655117, 73089227.30175616, 74276980.68276611, 76149036.61234654, 78025041.39562917, 80954345.3200243, 83664671.80024146, 84414279.74991463, 86101299.33162266, 88426942.9459869, 90894794.54575321, 92532722.73542672, 93691706.68833116, 96380575.21880803, 97861274.12627986, 102938119.04681829, 106017318.93907093, 107595546.34707843, 120220160.26126394, 124077345.56316102, 127402846.12913562, 129586165.35765763, 130328233.05989943, 139836499.28292927, 140712662.24072105, 145520876.82784113, 151304077.69508296, 162347246.31884667, 168833337.79894564, 179783514.28600648, 183617055.68996063, 204491705.7794369, 370511075.4827732]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52318.662857332325, 99629.61082689212, 161826.77571329504, 283505.0078985552, 633048.3610424118, 728245.5004845074, 972021.0376706264, 3756241.60834799, 4261796.251455404, 4339820.095969596, 8357399.500243394, 10283557.314422134]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {}; Zero pivot lines (0):
```text
```

Conditions: `[{"time": 1795764321.3869982, "available_bytes": 6962892800, "load_average": [6.080078125, 8.64013671875, 11.82080078125]}, {"time": 1795764381.387601, "available_bytes": 6777442304, "load_average": [6.41552734375, 8.2529296875, 11.4853515625]}, {"time": 1795764441.3896096, "available_bytes": 6665064448, "load_average": [6.51513671875, 7.94677734375, 11.17529296875]}, {"time": 1795764501.3902643, "available_bytes": 7718080512, "load_average": [5.76220703125, 7.4677734375, 10.806640625]}]`

### E2S

squared interpolation weights, normalized per coarse column; singleton and pinned classes may overlap
two-pass global rigid-mode orthonormalization, then B_a^T B_a symmetric Jacobi; eigenvalue cutoff 1e-14*lambda_max (singular-value resolution 1e-7); raw rigid-field zero columns retained separately

| asz | aggregates | B_a zero column | B_a rank<6 | pinned |
| --- | --- | --- | --- | --- |
| 1 | 11 | 0 | 11 | 0 |
| 2 | 8 | 0 | 8 | 0 |
| 3 | 2 | 0 | 1 | 0 |
| 4 | 4 | 0 | 0 | 0 |
| 6 | 7 | 0 | 0 | 0 |
| 7 | 4 | 0 | 0 | 0 |
| 8 | 9 | 0 | 0 | 0 |
| 9 | 2 | 0 | 0 | 0 |
| 10 | 1 | 0 | 0 | 0 |
| 11 | 2 | 0 | 0 | 0 |
| 12 | 2 | 0 | 0 | 0 |
| 14 | 3 | 0 | 0 | 0 |
| 15 | 1 | 0 | 0 | 0 |
| 17 | 2 | 0 | 0 | 0 |
| 18 | 1 | 0 | 0 | 0 |
| 19 | 2 | 0 | 0 | 0 |
| 20 | 1 | 0 | 0 | 0 |
| 23 | 2 | 0 | 0 | 0 |
| 24 | 3 | 0 | 0 | 1 |
| 25 | 1 | 0 | 0 | 0 |
| 27 | 2 | 0 | 0 | 0 |
| 28 | 1 | 0 | 0 | 1 |
| 30 | 1 | 0 | 0 | 0 |
| 33 | 1 | 0 | 0 | 0 |
| 34 | 1 | 0 | 0 | 0 |
| 35 | 3 | 0 | 0 | 0 |
| 37 | 1 | 0 | 0 | 0 |
| 39 | 1 | 0 | 0 | 0 |
| 41 | 1 | 0 | 0 | 0 |
| 42 | 2 | 0 | 0 | 0 |
| 43 | 3 | 0 | 0 | 0 |
| 44 | 1 | 0 | 0 | 0 |
| 49 | 1 | 0 | 0 | 0 |
| 51 | 1 | 0 | 0 | 0 |
| 52 | 1 | 0 | 0 | 0 |
| 53 | 1 | 0 | 0 | 0 |
| 58 | 1 | 0 | 0 | 0 |
| 64 | 1 | 0 | 0 | 0 |
| 65 | 1 | 0 | 0 | 0 |
| 67 | 1 | 0 | 0 | 0 |
| 73 | 1 | 0 | 0 | 0 |
| 74 | 1 | 0 | 0 | 0 |
| 91 | 1 | 0 | 0 | 0 |
| 94 | 1 | 0 | 0 | 0 |

Local B_a zero-column/rank cases and all pinned aggregates (larger rank-deficient aggregates remain separate from singleton zero-row blocks):

| block | asz | pinned | B_a rank | B_a zero columns | raw rigid-field zero columns |
| --- | --- | --- | --- | --- | --- |
| 1 | 24 | PASS | 6 | [] | [] |
| 18 | 28 | PASS | 6 | [] | [] |
| 26 | 1 | FAIL | 3 | [] | [] |
| 27 | 1 | FAIL | 3 | [] | [] |
| 30 | 1 | FAIL | 3 | [] | [] |
| 31 | 1 | FAIL | 3 | [] | [] |
| 59 | 3 | FAIL | 5 | [] | [] |
| 61 | 2 | FAIL | 5 | [] | [] |
| 70 | 2 | FAIL | 5 | [] | [] |
| 74 | 2 | FAIL | 5 | [] | [] |
| 75 | 1 | FAIL | 3 | [] | [] |
| 76 | 2 | FAIL | 5 | [] | [] |
| 78 | 1 | FAIL | 3 | [] | [] |
| 79 | 2 | FAIL | 5 | [] | [] |
| 80 | 1 | FAIL | 3 | [] | [] |
| 84 | 1 | FAIL | 3 | [] | [] |
| 86 | 2 | FAIL | 5 | [] | [] |
| 87 | 2 | FAIL | 5 | [] | [] |
| 89 | 1 | FAIL | 3 | [] | [] |
| 90 | 1 | FAIL | 3 | [] | [] |
| 94 | 1 | FAIL | 3 | [] | [] |
| 95 | 2 | FAIL | 5 | [] | [] |

Zero-row blocks

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |
| 26 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 27 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 30 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 31 | 1 | FAIL | [3, 4, 5] | 0 | 3.0926355e+08 |
| 75 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 78 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 80 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 84 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 89 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 90 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |
| 94 | 1 | FAIL | [3, 4, 5] | 0 | 2.6958802e+09 |

Numerically singular without zero rows

| block | asz | pinned | zero rows | lambda min | lambda max |
| --- | --- | --- | --- | --- | --- |

Level 1 eigenvalues: `[51451.67720861318, 93909.35594141897, 144794.56241106137, 279554.23258453695, 513563.3356780942, 975147.2414736658, 3425330.273208989, 4710980.312396489, 5324063.451006219, 6485068.862178198, 8923330.483372513, 12739906.858584808, 16697597.398176698, 19513002.926665526, 26895493.525262713, 27964112.604614772, 28895682.09513979, 31882850.57768875, 32511925.56643726, 34901849.65197497, 35764464.31626831, 38754892.167770304, 39787811.53596969, 40608868.951289915, 42239507.84836916, 42798372.674193636, 44142086.8788181, 44985379.93421046, 47447544.23520918, 48897729.66661766, 50460047.59507284, 52399834.08589166, 53969688.84037659, 54624301.42033889, 55715967.95429888, 56818420.58651869, 57496131.136554204, 59950006.74663716, 62408947.318101004, 63559877.00740373, 65043280.72955314, 65745484.82417437, 68337720.35652459, 68687878.49007224, 71574378.58859645, 72906087.15655117, 73089227.30175616, 74276980.68276611, 76149036.61234654, 78025041.39562917, 80954345.3200243, 83664671.80024146, 84414279.74991463, 86101299.33162266, 88426942.9459869, 90894794.54575321, 92532722.73542672, 93691706.68833116, 96380575.21880803, 97861274.12627986, 102938119.04681829, 106017318.93907093, 107595546.34707843, 120220160.26126394, 124077345.56316102, 127402846.12913562, 129586165.35765763, 130328233.05989943, 139836499.28292927, 140712662.24072105, 145520876.82784113, 151304077.69508296, 162347246.31884667, 168833337.79894564, 179783514.28600648, 183617055.68996063, 204491705.7794369, 370511075.4827732]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

Level 0 eigenvalues: `[52318.662857332325, 99629.61082689212, 161826.77571329504, 283505.0078985552, 633048.3610424118, 728245.5004845074, 972021.0376706264, 3756241.60834799, 4261796.251455404, 4339820.095969596, 8357399.500243394, 10283557.314422134]`

| small eigenvalue | singleton weight | pinned-aggregate weight |
| --- | --- | --- |

shift_inblocks counts: []; Zero pivot row distribution: {'3': 11, '161': 1, '167': 1, '185': 1, '191': 1, '455': 1, '473': 1, '485': 1, '509': 1, '539': 1, '545': 1, '569': 1}; Zero pivot lines (22):
```text
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 161
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 167
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 185
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 191
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 455
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 473
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 485
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 509
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 539
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 545
[0] <sys> PetscKernel_A_gets_inverse_A_5(): Zero pivot, row 3
[0] <mat:seqaij> MatInvertDiagonalForSOR_SeqAIJ_Inode(): Zero pivot, row 569
```

Conditions: `[{"time": 1795764504.5807917, "available_bytes": 7714066432, "load_average": [5.76220703125, 7.4677734375, 10.806640625]}]`
<!-- revised-gamg:end -->
