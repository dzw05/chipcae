# Product fem_vem.solid / pmg_colagg evidence

The product dispatch uses the existing `colgmg_highar` two-level component.
The implementation name follows the architect's 2026-12-12 11:30 erratum to
I22 §7; `variant=colgmg_highar` is diagnostic text, outside the result contract.
No component algorithm, schema, public interface, tolerance or iteration budget
is changed.

**Status: stopped at an out-of-scope E2E acceptance failure.** The two changed
CTest entries pass, and the 4×4 mechanics residual/iteration/C7/C8 gates pass.
The prescribed temporary card-A harness still reports overall `verdict=fail`:
its C2/W1 checks require FVM cell-center method strings and an `fvm.solid`
residual event. Its PC audit reads only `FVM_LINEAR`, ignores the actual
`VEM_LINEAR` request/observation and compares the thermal `gamg` against the
mechanical `pmg_colagg` request. C1/C2/W1/C9 are false. These checks belong to
`tools/vv/real_case_e2e.py`, explicitly excluded from this card. Per the stop
instruction, no driver assertion was changed and no 8/16 refinement or further
numerical rerun was attempted. This is not a completed E2E acceptance.

The component uses a true relative residual gate of 1e-12, a total budget of
1000 CG iterations and its existing restart limit. Acceptance separately requires
at most 500 reported iterations and independently recomputed relative residual
at most 1e-12. The product's existing `kResidualDoor=1e-7` is an internal guard
and provides no evidence for the 1e-12 acceptance gate. Case
`solver.linear.rtol` and `max_iter` are not read by this mechanics path.

Each MPI rank solves the complete serial AIJ system on `PETSC_COMM_SELF`.
The np1/np2 check tests redundant result consistency, not parallel scalability.
Zero RHS retains `pc_used=none` and bypasses the component. Unsupported inputs
return the component's reason without a Result or a fallback.

## Environment and commands

Linux box, Release, GCC 14, MFEM 4.10.0, PETSc 3.24.3 with hypre 3.2.1,
parallel HDF5, one OpenMP/OpenBLAS thread. Baseline: `d35818f3`.
Set `EVIDENCE_DIR` to the external task log directory and `BUILD` to the Release
build directory; generated inputs and output fields are kept outside the repo.
All build/test tools use the task shim first on PATH and at most two build jobs.
Measurements start only with load at most 6 and MemAvailable at least 4 GiB;
the per-process RSS limit is 4096 MiB.

```sh
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_PETSC=ON \
  -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_ECAD=ON \
  -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_JSONCONS=ON \
  -DCHIPCAE_MATERIAL_ENABLE_PYTHON=OFF -DCHIPCAE_WARNINGS_AS_ERRORS=ON \
  -DCMAKE_PREFIX_PATH="$DEPS_PREFIXES" -DCMAKE_MODULE_PATH="$PETSC_FINDERS" \
  -DMFEM_DIR="$MFEM_CONFIG_DIR" -DHDF5_ROOT="$HDF5_PREFIX" \
  -DPython3_EXECUTABLE="$PYTHON" \
  -DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE="$REFERENCE_SOLVER" \
  -DCHIPCAE_REGION_UNION_COMPARISON_BASE=d35818f3
cmake --build "$BUILD" --parallel 2 --target \
  chipcae_test_product_thermoelastic chipcae_test_product_cli \
  chipcae_test_product_vem_copper chipcae_test_product_closed_loop \
  chipcae_test_colgmg_highar chipcae_test_colgmg_highar_wire \
  chipcae-import chipcae-solve
ctest --test-dir "$BUILD" -j1 --output-on-failure \
  -R '^(solve_product_(thermoelastic|cli|vem_copper|closed_loop)|solve_colgmg_highar_(maps|rbm|rap_spd|analytic|ar_scan|wire_.*)|iotmc_thermo_mech_chain|iosp_product_io_stats)$'
```

The actual I/O stats test name is `iosp_product_io_stats` (the brief calls it
`io_stats_product_run`, its directory name). The unrelated PieceUnion cache
arguments only satisfy its existing configure-time reference requirement.

## Acceptance results

| Check | Result |
| --- | --- |
| Clean `d35818f3` baseline regression | 16/16 passed, 531.32 s |
| New acceptance before implementation | Both CTest entries failed on the old unconditional rejection |
| New acceptance after implementation | 2/2 passed, 14.63 s; C++ checks 6/6 |
| Hex27 analytic solve | reason 2, 14 iterations, 0 restarts, displacement error 6.5451116748604932e-14 |
| Hex27 product / independently accumulated relative residual | 4.2202744707388197e-13 / 4.2203271411348275e-13 |
| Hex27 component relative residual | 4.2197859288788629e-13 |
| Wrong essential count / insufficient free column support | Both reject with `vem/solver`, `pmg_colagg unsupported`, and the exact component reason |
| Zero RHS / invalid PC | Pass; zero RHS observes `none` |
| Coupled CLI displacement error | 6.4899152953750916e-14; requested and used PC both pmg_colagg |
| Cut order 1 / order 2 | Both succeed; displacement errors 7.9999723656512278e-14 / 4.4403457480341464e-14 |
| 4×4 np1 repeats C7 / np1–np2 C8 | Both true; C8 uses the existing 1e-8 relative tolerance |
| Overall card-A E2E verdict | FAIL: C1/C2/W1/C9; outside this card's file scope |
| 8/16 refinement / ratio at most 1.5 | Not run after the stop |
| Full regression after implementation | Not run after the stop; only the two changed CTest entries were rerun |
| boomeramg comparison / before–after PC digests | Baseline digests captured; branch comparison not run after the stop |

4×4 board mechanics measurements (2673 matrix rows, including six essential
rows; 397496 fine nonzeros):

| Run | reason / iterations / restarts | Product relative residual | Component relative residual | Independent row accumulation | setup s | solve s | peak RSS MiB |
| --- | --- | --- | --- | --- | --- | --- | --- |
| np1 r1 | 2 / 14 / 0 | 3.943413461251265e-13 | 3.5913238373604985e-13 | 3.2972676211730977e-13 | 0.017797306 | 0.058043608 | 62.421875 |
| np1 r2 | 2 / 14 / 0 | 3.943413461251265e-13 | 3.5913238373604985e-13 | 3.2972676211730977e-13 | 0.016185710 | 0.055803596 | 62.4609375 |
| np2 r1 (max timing/RSS across ranks) | 2 / 14 / 0 | 3.9695066573180007e-13 | 3.4767414141757089e-13 | 3.102166326819144e-13 on both ranks | 0.023806687 | 0.060784644 | 64.0078125 |

Every run has coarse dimension 411, coarse nonzeros 27231, coarse factor
nonzeros 34831 and operator complexity 1.0685063497494314. The component's
API has no setup-stage RSS observation: that diagnostic is `nan`; its final
high-water mark is reported as `rss_after_solve_mib` and `peak_rss_mib`.
The external observer dumps the unchanged PETSc A/b/x after each outer solve;
the independent checker accumulates CSR rows in extended precision without
calling PETSc MatMult or the component residual routine. Its diagnostic I/O
is included in the displayed solve timings. All three product solves exited 0.
The harness's source stamp is `ba7bf29`; that is its driver checkout, not the
solver source. The solver is built from this card's `d35818f3` plus its in-scope
changes; no earlier unmerged implementation is stacked on this branch.

The np1 repeat driver digest is
`9921befeea3721f6f464452cb570e1fb03b869e75149cbbb051c3a0104be4c21`
on both runs. The np2 digest is
`90bdec38f9e383bb8d01feb03623224490ed34cdec5a1503dc066352747521d8`;
C8 compares fields with its existing tolerance rather than requiring this hash
to match np1. Thermal double residuals are 1.0492983268982436e-12 (np1) and
5.847238320903379e-13 (np2). An explicit thermal Dot2 exit diagnostic was not
captured; the full thermal acceptance is not claimed here.

Existing component refinement evidence from the successful baseline ar-scan
(the component files are unchanged):

| Case | DOFs | Iterations | True relative residual | Peak RSS MiB |
| --- | --- | --- | --- | --- |
| A-ar33-e1 | 39975 | 14 | 9.748831399030118e-13 | 272.8828125 |
| H-ar33-40x24 | 154791 | 15 | 4.4687840115946245e-13 | 981.83984375 |
| L-20x12 | 107625 | 19 | 6.569715296463585e-13 | 981.83984375 |
| L-40x24 | 416745 | 21 | 2.655606292339108e-13 | 2683.53515625 |

H/A iteration ratio is 15/14 = 1.0714285714; L refinement ratio is
21/19 = 1.1052631579. Existing component assertions passed without changes.
The larger baseline wire_stack also passed, in 346.57 s, with observed
VmHWM 3676848 KiB (3590.671875 MiB), below this card's 4096 MiB ceiling.

Baseline uncut np1 displacement `VTKHDF/hex/PointData/U` SHA256:

| PC | Baseline hash | Branch hash |
| --- | --- | --- |
| gamg | 677bea0b0f02d151c4a32ea19584d05a79d193033aac8950341b47ac667f2512 | Not measured after stop |
| boomeramg | 20ffad0220e42d29b7f55b4d5c0649a852392379927b592e531490912c01da9c | Not measured after stop |

Additional evidence commands (external tooling and generated artifacts only):

```sh
ctest --test-dir "$BUILD" -j1 -V \
  -R '^(solve_product_thermoelastic|solve_product_cli)$'
CARDA_MECH=fem_vem.solid CARDA_LINEAR='{"preconditioner":"pmg_colagg"}' \
CARDA_MESH='{"nx":4,"ny":4,"levels":0,"max_ratio":100,"min_elems_per_layer":1}' \
CHIPCAE_IMPORT_EXE="$BUILD/kernel/chipcae-import" \
CHIPCAE_PREVIEW_EXE="$BUILD/preview/chipcae-preview" \
CHIPCAE_SOLVE_EXE="$BUILD/apps/chipcae-solve/chipcae-solve" \
CHIPCAE_MPIEXEC="$MPIEXEC" PRODUCT_MATRIX_EVIDENCE="$EVIDENCE_DIR/board4-matrices" \
LD_PRELOAD="$EVIDENCE_DIR/capture/build-mpi5/libproduct_matrix_capture.so" \
"$PYTHON" "$CARDA_HARNESS" warpage pmg-product-4
"$PYTHON" "$EVIDENCE_DIR/check_matrix.py" "$EVIDENCE_DIR/board4-matrices"
```

The observer is built separately with plain cmake, Release, PETSc pkg-config,
the matching MPI wrapper and `OMPI_CXX` set to the system C++ compiler. It is
not a repository dependency, product change, solver replacement or refinement.

External task-log basenames (prefix `solve-ls-femvem-pmg-colagg-product-`):
`configure.log`, `baseline-build.log`, `preview-build.log`, `baseline-tests.log`,
`baseline.xml`, `red-build.log`, `red-tests.log`, `impl-build.log`,
`unit-tests.log`, `unit.xml`, `main-digests.log`, `board4.log`,
`board4-independent.log`, `wire-stack-rss.log` and the resource-gate logs.
The card-A run directory `runs/pmg-product-4` contains `summary.json`, decoded
VEM_LINEAR observations and all subprocess logs. External `*-evidence/`
contains baseline ar-scan JSON records, baseline field digests, the preserved
main solver, the matrix observer/checker and generated binary matrices.
No generated case or field data is committed.

## Scope and test changes

- The old C++ assertion rejected every `pmg_colagg` request. Its replacement
  checks explicit component rejection for the existing overconstrained fixture;
  added pure Hex27 coverage requires actual two-level PCMG, successful explicit
  dispatch, analytic displacement and two independent residual checks. A thin
  prism checks the component's insufficient-support reason.
- The old CLI `colagg` case required a nonzero exit. Its replacement requires
  success on the existing uncut coupled fixture and verifies displacement and
  requested/used PC. Each existing cut fixture is additionally run with
  `pmg_colagg`; failure must explain its cause, publish no displacement, and
  contain no fallback PC observation.
- Existing gamg/boomeramg, missing/direct PC and other assertions, thresholds and
  timeouts are unchanged. No CMake registration is added.

The supplied resume description did not match the worktree: HEAD was the clean
baseline `d35818f3`, with the old rejection and tests, and no earlier task
implementation or failing-acceptance commit. Tests were therefore revised
before implementation in this pass, without a separate failing-test commit.

## Unverified scope

Real board scale, macOS arm64 behavior and Mac peak RSS are not measured here.
No Mac command or real customer dataset is used. Cut-column support is measured
only on the synthetic cases above and is not expanded by this change.
