# RB1 package check v2 — evidence index

**BLOCKED; #497 HOLD remains.** Evidence date: 2026-12-18.
Contract: `I22@fem-vem-ls-interface/1.0`. The original package
fails the FEM+VEM routing/parameter contract. Independent synthetic thermal and
noncut warpage pass; synthetic assembly fails with two observed SIGKILLs; the
cut sample solves but retains failing W5/C9 checks. None of these results releases
the real board. No package workload or package script, including dry-run, ran.

This index is the only repository change. Product, tests, assertions, CMake,
existing reports, archive and unpacked inputs are unchanged. Generated parameters,
probes, machine paths, full logs and run records stay outside Git. `$SOURCE`,
`$BUILD`, `$PKG`, `$TMP` and `$AUDIT` below are operator-supplied external locations;
artifact names identify retained local evidence, not repository attachments.

## Baseline and source audit

HEAD and local `origin/main` before this documentation commit were both
`fe1da004bc88eaf11711e022481179113cbdd3cb`, newer than the brief's `6059beac`.
`git merge-base --is-ancestor <merge> HEAD` returned 0 for every row below.
Source locations refer to this baseline, not to an unbuilt branch or prototype.

| Merge | Relevant behavior and baseline source |
|---|---|
| #482 `9d16562d` | Whole-column `pmg_colagg`; read actual PC and require two-level PCMG after component solve: `solvers/fem/src/product_thermoelastic.cpp:1077–1156`. The supplied pr482 ruling requires this observed-PC check. |
| #487 `0b6f1b0e` | Optional mechanics selection, literal solver chain, explicit supported PC, separate thermal/mechanical diagnostics: `tools/vv/real_case_e2e.py:629–708,778–787,1161–1230`. Default remains FVM. |
| #510 `e3034da1` | Real primary solve/readback first-fault stop under `--no-resource-retry`: driver `1663–1672,1873–1905`. |
| #502 `9b40b124` | Map/integrate temperature increment relative to reference: product `660–681`; uniform reference has zero load. |
| #516 `7d80d3ff` | Synthetic fixed-face W3, uniform W4, noncut FEM/direct W5; real nullable branch with primary guard: driver `1473–1572`. Supplied pr516 ruling checked against this code. |
| #532 `f799f8d8` | Symmetric thickness grading: `mesh/background/src/tensor_grid.cpp:480–559`, stack schema grading mode. |
| #535 `ccf4c2be` | Symmetric thermal/warpage product regression registration and test: `tests/solve/product/test_rb1_symmetric_thermal_warpage_chain.py:54,122,258`. Does not change driver defaults. This old regression was not run as this card's acceptance. |
| #538 `67cc5c53` | Export layer-specific counts and symmetric grading: `geometry/ecad/src/ecad_model.cpp:74–119,319–332`, `kernel/src/stack_writer.cpp:32–36`. |
| #528 `1c83e682` | Assembly hierarchy/padding budget diagnostic test only: `tests/integration/mesh_p1/realcase_assembly_hierarchy_padding.cpp`. No package budget measurement follows from ancestry. |
| #534 `4e17f5bb` | CI/test inventory removes FVM mechanics requirements; no change to `_case` default dispatch. |

An additional baseline change matters: #540 (`fe1da004`) derives an omitted
application cell budget from available memory. Treating every omitted preview
or case budget as a fixed 50,000 would be incorrect here. See
`apps/chipcae-solve/src/case_loader.cpp:127–179,417–422,660` and
`mesh/background/docs/memory_budget/README.md`. The library floor remains 50,000.

## Original package: read-only integrity and static comparison

Every package-reading audit ran the brief's exact integrity subshell before
consumption and in `finally` afterwards. Each returned 0: archive SHA-256 exactly
`0f75ac17942f2ebed0ae71e5037677c1591410b37d60b2ed8c548b8b644c09f9`,
12 manifest lines, 12 distinct relative paths, 12/12 hashes OK. The external
wrapper also rejects empty manifests, absolute/parent-traversing paths, duplicate
paths, absent files and digest mismatch before reading parameters. INT/TERM raise
into cleanup; further catchable signals are ignored during final hashing.
Cleanup-on-exception was exercised by the failing package assertions; signal-time
integrity cleanup was implemented but not deliberately interrupted in this run.

The exact integrity command was executed with the brief's literal local paths;
only this sanitized template is published:

```bash
(
  set -e
  cd "$PKG"
  printf '%s  %s\n' "$EXPECTED_ARCHIVE_SHA256" pkg-real-2048.tgz | sha256sum -c -
  cd unpack-check
  test "$(awk '{print $2}' SHA256SUMS | sort -u | wc -l)" -eq 12
  test "$(awk 'END{print NR}' SHA256SUMS)" -eq 12
  sha256sum -c SHA256SUMS
)
```

All sequences and exporter expectations in the following package tables are
**static**, not executed events. Package locations use basenames: `P` =
`inputs/runs/real-case-e2e.params.json`, `AP` = assembly params of the same prefix,
`AD` = assembly document, `MM` = material-map, `ML` = materials. Source line
numbers are from the unmodified archive. `MISSING` means absent, distinct from
JSON `null`.

| Static comparison | S10 thermal | S11 warpage | S12 assembly | Source |
|---|---|---|---|---|
| Parameter selection | P | P, recursively identical to S10 | AP | `run-rb1.sh:498–503` |
| Path rewriting only | input, material_map, materials | Same three | input only; material_map MISSING; materials null | Script `325–352`; P `4–6`; AP `4–5` |
| Retained fields | All other recursive keys, types and values unchanged | Identical P | All other recursive keys, types and values unchanged | External recursive comparison and deep equality assertions |
| Script ASM_OK | Not consulted before these steps | Not consulted | Static 1: assembly input exists, no forbidden absolute path inside AD; relative dependencies exist | Script `358–364`; AD `3–14` |
| Driver validation after in-memory path relocation | Accepted by `_validate`, but external FEM+VEM guard rejects | Same | **Rejected before path/dispatch:** `missing required params.material_map` | Driver `635–636`; AD board mapping does not supply this top-level key |
| mechanics field | MISSING | MISSING | MISSING | P/AP complete key inventories |
| Static `_case` physics | `fvm.conduction` steady → `fvm.solid` | Same, including mechanics in S10 | Same if `_case` called directly; unreachable after validation failure | Driver `778–787` |
| Required chain | **BLOCKED:** must explicitly select `fem_vem.solid` | **BLOCKED** | **BLOCKED:** key rejection precedes chain | No package solve launched |
| Primary mesh | nx=56, ny=44, levels=0, max_ratio=100, min_elems_per_layer=1 | Same | 4,4,0,100,1 | P `8–14`; AP `7–13` |
| Refined metadata | nx=64, ny=64, cell_budget=100000; levels/max_ratio/min_elems MISSING | Same | 4,4,0,100,2; cell_budget=100000; `_status` present | P `15–19`; AP `14–22` |
| Fallback metadata | 40,32,0,100,1 | Same | 2,2,0,100,1 | P `23–29`; AP `31–37` |
| Primary case budget | MISSING → application-derived budget on this baseline | Same | Same; no measured package budget | Driver copies only `mesh`; loader locations above |
| Preview budget/minimum | Neither option forwarded; independent derived budget and importer layer minima | Same | Same | Driver `1641–1643`; preview may differ from case's explicit minimum |
| Loads, constraints, T_ref, linear | All MISSING in P: default loads listed below; rigid 3-2-1; 298.15 K; jacobi/1e-12 | Same | Same defaults in direct static `_case` only | Driver `36–39,778–787` |
| Case output | vtkhdf | vtkhdf | vtkhdf if reached | Driver `787` |
| CLI np / repeat / retry policy | 1 / 2 / disabled | Same | Same if reached | Script `489–490` |
| CLI outputs | Explicit `--out-root`; dated commit/kind subfolder | Same root, warpage subfolder | Same root, assembly subfolder | Script `490`; driver `1873–1943` |
| Parameter fields ignored for execution | `_note`, materials_note/label, mesh_note, mesh_refine/fallback, out_root | Same | Same plus scope, scope_note, parts_expected | Key-presence scan versus driver consumption |

Default loads are fixed temperature `face:zmin`, T=298.15 K, then convection
`face:zmax`, h=1000, T_inf=348.15 K. No package field explicitly requests
`pmg_colagg`. Refine/fallback dictionaries are metadata, not scheduled runs or
merged mesh defaults. Their missing members were not filled. The CLI's disabled
retry policy also precludes the legacy real timeout/signal mesh-halving attempt.

The recursive P↔AP diff was retained externally with presence and types. Beyond
path strings and the mesh differences shown above, case identifiers and explanatory
note strings differ; `materials` changes string→null, `material_map` changes
string→MISSING. AP adds scope/scope_note/parts_expected and refined `_status`,
levels/max_ratio/min_elems_per_layer. Both retain an identical ignored out_root
string and data_class=`real`. No nonpath field was changed by the in-memory
reproduction of the script's **three documented transformations**. Original
parameters were never rewritten to disk.

| Static material/geometry comparison | S10/S11 | S12 | Source / limitation |
|---|---|---|---|
| Material map | Explicit P mapping path | AD board mapping, same content; top-level AP key absent | P `5`; AD `6` |
| Material references, case-sensitive | copper/COPPER→copper; bt_resin_reference/BT_RESIN_REFERENCE→bt_hl832ns_eq; not_specified→unspecified_eq; copper_base→bt_eq | Same board mapping; lid material=copper | MM `2–7`; AD `14` |
| Mask mapping | layer:F.Mask, layer:B.Mask and both outer copper_base overrides→soldermask_lpi_eq | Same | MM `8–11` |
| Opening mapping | soldermask_opening→air_opening_reg | Same | MM `12` |
| Library IDs | cu, bt_eq, unspecified_eq, soldermask_lpi_eq, bt_hl832ns_eq, copper | AD resolves same library despite AP.materials=null | ML ID scan; AD `8` |
| Set comparison | Missing `{air_opening_reg}`; duplicate IDs `{}`; library-only `{cu}` | Same | Separate material refs from 11 numeric thickness entries and one string source note before set comparison |
| Trace entry/export | Reader supports Line/Arc/LineDesc and polygon artwork; thermal and FEM+VEM planar-metal laminate paths exist; real-board copper-entry acceptance is unmeasured | Same board | `ipc2581_reader.cpp:1266–1329,1577–1629`; `fvm_pipeline.cpp:185–190`; `product_pipeline.hpp:101–124` |
| Via entry/export | Plating metadata parsed; annular rings can export vertical copper | Same | `material_map.cpp:180–239,303–407`; `ecad_model.cpp:198–214,324–343` |
| Opening entry/export | Masks may be restored with mappings; enabled openings export role=opening | Same | `material_map.cpp:441–539,552–591`; `ecad_model.cpp:324–343` |
| Solver support boundary | Vertical orientation and opening role are rejected by current copper guard; importer support is insufficient | Same | `apps/chipcae-solve/src/copper_guard.hpp:7–20`, called from FVM thermal/mechanical assembly |
| Layer count expectation | Static XML: 21 stack entries = 8 conductor + 7 dielectric + 2 mask + 4 documentation/paste. Base retained=15; mapped positive unique masks can restore +2, hence expected board export=17 if prior validation/import gates pass | Board count plus actual part-induced splitting is unmeasured | Reader `213–241`; mask restoration `441–539`; exporter `319–350`; no package importer launched |

ASM_OK is only script file/path screening. It establishes neither valid driver
parameters, closed material membership, zero B-tier defects, product geometry
support nor a viable budget. The package note's historical 15-layer budget
arithmetic is not a measurement of the current mapped/exported stack.

Static script order is S10→S11→ASM_OK gate→S12. Each step has a resource gate,
invokes the driver with `--np 1 --repeat 2 --no-resource-retry`, and stops the
outer script on its first nonzero result (`run-rb1.sh:478–503`). Static driver
order, if permitted, is import→preview→solve np1_r1→readback→solve np1_r2→readback;
real inputs launch no auxiliary variants. These are inferred sequences only.

External package acceptance returned **1: three tests, three assertion failures,
zero errors/skips**. S10 and S11 observed `['fvm.conduction', 'fvm.solid']` against
required `['fvm.conduction', 'fem_vem.solid']`; S12 failed with the missing-key
message above. This is a package contract failure, not missing driver code.

## Exact repository acceptance and simulated controls

The brief's exact command was rerun from `tests/integration/real_case_e2e`:

```bash
python3 -m unittest -v \
  test_real_case_unit.FemVemContracts.test_femvem_case_selects_literal_physics_and_copies_other_fields \
  test_real_case_unit.FemVemContracts.test_femvem_requires_explicit_supported_preconditioner \
  test_real_case_unit.DriverControlFlow.test_femvem_real_missing_primary_keeps_pending_checks_without_launching \
  test_real_case_unit.DriverControlFlow.test_femvem_real_pipeline_nullable_checks_validate_and_persist \
  test_real_case_unit.DriverControlFlow.test_femvem_assembly_keeps_assembly_checks_and_recomputes_w_readiness \
  test_real_case_unit.DriverControlFlow.test_no_resource_retry_stops_on_plain_nonzero_exit \
  test_real_case_unit.DriverControlFlow.test_no_resource_retry_stops_on_readback_failure \
  test_real_case_unit.DriverControlFlow.test_no_resource_retry_stops_real_timeout_and_signal_at_first_failed_solve
```

Exit 0, `Ran 8 tests in 35.345s`, OK: testsRun=8, eight successes, zero
failures/errors/skips. The first two assert literal dispatch, copied fields and
explicit supported PC. Missing-primary preserves W3/W5=false and pending reasons,
without auxiliary solves. The real nullable test preserves W3/W5=null and original
explanations, validates C9=true and the persisted record. The assembly test keeps
A1–A3, recomputes FEM+VEM readiness, includes W1/W2/W4 and excludes W3/W5. The final
three selectors are simulated failure controls only; no FVM mechanical product
validation is claimed.

The pr516 real-primary explanations remain exactly:

- `W3: Rigid321 mean diagnostic only, tolerance 待定`
- `W5: FEM comparison is a synthetic noncut assertion; real result diagnostic only`

Allowed null depends on primary existence and those notes. Missing primary stays
false; it cannot inherit this exemption. No actual real-board numerical run was
used to establish nullable behavior.

External FEM+VEM controls used generated `thermal_params` inputs labelled `real`,
explicit `fem_vem.solid`, and fake executables. They reused `_solve_run`, actual
readback and persisted `run_record`; fake PC=gamg is supported but supplies no
pmg_colagg numerical evidence. Twelve subcases covered each fault at np1_r1,
np1_r2 and np2_r1. Exit 0: `Ran 1 test in 19.332s`, OK, all 12 subcases completed,
zero skips. Eight additional real shell-loop simulations covered each fault at
np1_r1/r2, using the CLI and `|| exit 1`; every outer loop exited 1 and created no
later warpage/assembly output directory.

| Simulated fault | Final command stage | exit_code | status_detail |
|---|---|---|---|
| Ordinary solve failure | solve_<failed-run> | 14 | null |
| Missing-output readback | readback_<failed-run> | 12 | null |
| Timeout | solve_<failed-run> | `"timeout"` | `"timeout"` |
| SIGTERM | solve_<failed-run> | -15 | `"signal:15"` |

Assertions checked failed outcome, `resource_retry="disabled"`, exact
stage/code/detail copy from the last command to stop_reason, command order ending
at that failure, attempts=[], unchanged mesh/physics, no retry directory,
no auxiliary call and no later scheduled solve. The shell extension checked no
later outer kind. Temporary fake fixtures were inspected before cleanup; sources,
result summaries and logs remain external. None is numerical product evidence.

## Release build and independent product measurements

The existing external TDD Release build was reused at the identical baseline.
Fresh target build verification returned 0 (`ninja: no work to do`); effective
cache and source root were checked. No product rebuild from a different revision
or stub was substituted. ECAD, HDF5, MPI, MFEM, JSONCONS, OCCT, PETSc and assembly
geometry are all ON; CMAKE_BUILD_TYPE=Release. MFEM uses PETSc and PETSc defines
PETSC_HAVE_HYPRE=1. Actual W3 runs also exercise boomeramg. Configuration uses the
existing PieceUnion reference/baseline solely to meet CMake requirements, not as
this card's numerical evidence. Kokkos/I1 configuration warnings are not passes.

Sanitized configuration/build/environment template (dependency paths supplied by
operator; plain build tool names, shared-slot shim retained first in PATH):

```bash
cmake -S "$SOURCE" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_BUILD_TESTS=ON \
  -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_MPI=ON \
  -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ENABLE_OCCT=ON \
  -DCHIPCAE_ENABLE_PETSC=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON \
  -DMFEM_DIR="$MFEM_CONFIG_DIR" -DPETSC_DIR="$PETSC_PREFIX" \
  -DCMAKE_MODULE_PATH="$PETSC_FINDERS" -DHDF5_DIR="$HDF5_CONFIG_DIR" \
  -DOpenCASCADE_DIR="$OCCT_CONFIG_DIR" -DCMAKE_PREFIX_PATH="$DEPENDENCY_PREFIXES" \
  -DCHIPCAE_REGION_UNION_CONVEX_REFERENCE="$BASELINE_JSON" \
  -DCHIPCAE_REGION_UNION_COMPARISON_BASE="$BASELINE_SHA" \
  -DMPI_CXX_COMPILER="$MPI_CXX" -DMPIEXEC_EXECUTABLE="$MPIEXEC"
cmake --build "$BUILD" --target chipcae-import chipcae-preview chipcae-solve sp4_step_fixtures -j2
export CHIPCAE_IMPORT_EXE="$BUILD/kernel/chipcae-import"
export CHIPCAE_PREVIEW_EXE="$BUILD/preview/chipcae-preview"
export CHIPCAE_SOLVE_EXE="$BUILD/apps/chipcae-solve/chipcae-solve"
export SP4_FIXTURE_GENERATOR="$BUILD/sp4-step-fixtures/sp4_step_fixtures"
```

First assembly fixture generation failed with exit 127:
`error while loading shared libraries: libTKCAF.so.7: cannot open shared object file`.
`ldd` and existing files located the missing transitive OCCT search path. Supplying
that existing library directory through LD_LIBRARY_PATH made generation succeed.
This environment correction did not modify CMake, product, fixtures or assertions.

Fresh external directories were generated for thermal, warpage, assembly, noncut
and cut. The first two and both additional boards start with `thermal_params`;
assembly uses `assembly_params` and the same Release STEP generator/importer.
All select mechanics=`fem_vem.solid`, rigid 3-2-1, explicit pmg_colagg and rtol=1e-12.
`_validate` accepted each; `_case` inspection asserted aligned_cartesian_cut,
ordered steady fvm.conduction→fem_vem.solid and temp_from=thermal. Default reference
is 298.15 K. The cut sample changes one generated exterior vertex, leaving the
same footprint through thickness to preserve whole columns. No fixture was
modified after observing its numerical result.

The brief's CLI loop ran exactly, with a memory/load admission check inserted
before each kind. Nonzero CLI exit stops the outer loop. Additional cut/noncut
samples are separately admitted measurements, not retries of a failed kind:

```bash
for kind in thermal warpage assembly; do
  # External guard: MemAvailable >= 4 GiB and load1 <= 6, else no launch.
  python3 tools/vv/real_case_e2e.py "$kind" --params "$TMP/$kind.json" \
    --source-root "$PWD" --out-root "$TMP/out-$kind" --np 1 --repeat 2 --no-resource-retry || exit 1
done
# Additional fresh inputs, each with the same resource guard:
python3 tools/vv/real_case_e2e.py warpage --params "$TMP/noncut.json" --source-root "$PWD" --out-root "$TMP/out-noncut" --np 1 --repeat 2 --no-resource-retry
python3 tools/vv/real_case_e2e.py warpage --params "$TMP/cut.json" --source-root "$PWD" --out-root "$TMP/out-cut" --np 1 --repeat 2 --no-resource-retry
```

| Workload admission | MemAvailable KiB | load1 | Backend |
|---|---:|---:|---|
| Thermal | 8,709,716 | 3.7451 | CPU, np1, gpus=0 |
| Warpage | 8,677,552 | 3.8584 | Same |
| Assembly | 8,730,388 | 3.8774 | Same |
| Additional noncut | 8,156,860 | 4.1958 | Same |
| Additional cut | 7,797,388 | 4.7441 | Same |

Ambient load subsequently exceeded 6; product boundary probes were withheld on
those admissions. They later ran when resources qualified; this is an admission
recheck, not a retry or downshift of a numerical workload. No queued build was
killed. OMP/OpenBLAS thread counts were 1.

For thermal, warpage and the additional noncut/cut boards the measured command
order was import(0)→preview(0)→solve_np1_r1(0)→readback_np1_r1(0)→
solve_np1_r2(0)→readback_np1_r2(0), followed by the applicable auxiliaries.
Event decoding and result-summary readback completed for all eight primaries.

The following values are **measured on independent synthetic inputs**. Wall time
is the sum of recorded child command times, including auxiliaries/readback; RSS
is the largest per-child `wait4` high-water mark, not summed memory. Cell counts
come from main VTKHDF; assembly has preview-only cell evidence.

| Sample | CLI exit | Preview cells | Main hex / cut | Total command s | Peak RSS KiB |
|---|---:|---:|---|---:|---:|
| thermal | 0 | 128 | 128 / 0 | 6.500046 | 77932 |
| warpage | 0 | 128 | 128 / 0 | 17.657101 | 253088 |
| assembly | 1 | 32832 | None / None | 1070.484168 | 8700288 |
| noncut | 0 | 128 | 128 / 0 | 17.724407 | 253124 |
| cut | 1 | 128 | 96 / 32 | 15.586353 | 250184 |

`None` in the main-cell table means unmeasured. Assembly's main cells, iterations,
residuals, temperature rise, warpage and repeated digests are unavailable.

| Sample | Thermal PC / iterations / diagnostic residual | Mechanical PC requested=used / iterations / true norm ratio | T_max K / rise above reference K | Warpage PV m | Energy imbalance |
|---|---|---|---|---|---|
| thermal | gamg / 55 / 8.52068512672788e-13 | pmg_colagg / 14 / 4.13051652264194e-13 | 321.872265197551 / 23.7222651975511 | 7.32146972889556e-06 | 7.89168097561605e-14 |
| warpage | gamg / 55 / 8.52068512672788e-13 | pmg_colagg / 14 / 4.13051652264194e-13 | 321.872265197551 / 23.7222651975511 | 7.32146972889556e-06 | 7.89168097561605e-14 |
| assembly | Unmeasured | Unmeasured | Unmeasured | Unmeasured | Unmeasured |
| noncut | gamg / 55 / 8.52068512672788e-13 | pmg_colagg / 14 / 4.13051652264194e-13 | 321.872265197551 / 23.7222651975511 | 7.32146972889556e-06 | 7.89168097561605e-14 |
| cut | gamg / 56 / 9.28304672357267e-13 | pmg_colagg / 76 / 9.02174580687145e-13 | 321.866262734912 / 23.7162627349117 | 7.1934989818922e-06 | 4.46760688872078e-13 |

For each of the eight successful primary solves (two each in thermal, warpage,
noncut and cut), assertions reused `_check_femvem_linear` and checked ordered
thermal then mechanics events, exactly thermal FVM_LINEAR with PC=gamg,
VEM_LINEAR pc_requested=pc_used=pmg_colagg, positive reason/RHS, finite true norm
ratio <=1e-12 and mechanical iterations <=500. Mechanical reason=2 in these
runs. Noncut residual_norm/rhs_norm is
1.240403312735756e-10 / 300.3022275631467; cut is
2.7509078064039386e-10 / 304.91967578034604. Actual product stderr reports
`pc=pmg_colagg levels=2`, `variant=colgmg_highar`, consistent with #482's live-PC
check. Whole-column suitability was therefore measured for both exterior shapes.
The component's own residual diagnostic and VEM_LINEAR's recomputed norm ratio
are retained separately; the table uses the latter, which the driver gates.

The case retains rtol=1e-12. The driver preserves its existing note claiming
FEM+VEM does not read case rtol/max_iter, but that note needs qualification at this
baseline: #501 (`c2b815f8`, also verified ancestor) copies explicitly present
options in `apps/chipcae-solve/src/product_pipeline.hpp:25–28`; gamg/boomeramg
consume them at `product_thermoelastic.cpp:1186–1193`. The pmg_colagg branch instead
delegates to a component input without these options (`1077–1122`), whose own
residual gate is 1e-12 and iteration budget 1000
(`solvers/fem/src/colgmg_highar.cpp:22–23,299`). The driver independently requires
the measured <=1e-12 norm ratio and <=500 iterations. Thermal problem construction
also reads caller options (`fvm_pipeline.cpp:121–122`). No stale driver note was
edited and no parameter-honoring claim was inferred from a passed norm gate.

The thermal residual is retained with the driver's diagnostic semantics; no
extra thermal residual threshold was invented. C2/C4/C5 assertions checked
finite exported values and fields, energy imbalance <=1e-9, and exact methods:
`FVM cell centers`,
`Hex27 Q2 + prism VEM k=2 top point DOFs; least-squares plane removal`, and
`Hex27/prism point DOFs`. No FVM mechanical solve/event appears in the executed
main chains. Point-based mechanical DoFs in the driver are output rows times
three, not an internal solver DoF count; cut thermal merged-control-volume
counts remain unmeasured. Optional T_cell extrema are absent and remain absent.

Each successful pair has identical repeated digests:

| Sample | Both np1_r1 and np1_r2 digest SHA-256 |
|---|---|
| thermal | `f4ee44b6e1411f68cc4f1c708b7750a3b2a24609ea59ad70e3a4f2d49a642890` |
| warpage | `f4ee44b6e1411f68cc4f1c708b7750a3b2a24609ea59ad70e3a4f2d49a642890` |
| noncut | `f4ee44b6e1411f68cc4f1c708b7750a3b2a24609ea59ad70e3a4f2d49a642890` |
| cut | `d1435bb053e3ad0ce6140d6cb1460ab6de1429378e5fae5f8c079a9bfc5d19c9` |

C8 remains unassessed: np2 was not run for product measurements. Simulated np2
first-fault coverage cannot supply C8 numerical evidence.

| Auxiliary product assertion | Warpage | Additional noncut | Additional cut | Assembly |
|---|---|---|---|---|
| W3 fixed face:zmin, explicit boomeramg | true; constrained max abs U=0 exactly | true; 0 exactly | true; 0 exactly | Excluded by assembly contract |
| W4 uniform 298.15 K | true; maximum temperature error=0 K; U/PV/U_mag exactly 0 | Same | Same | true; same exact-zero measurements |
| W5 independent reference | true | true | Reference not run: cut inapplicable; stored check remains false | Excluded |

W4 checked all exported point temperatures within four ULPs of reference and all
point displacement components exactly zero, using the existing `_check_w4` and
HDF5 readback. W3 used the existing `_check_w3`, fixed constraints and explicit
boomeramg with pc_requested=pc_used=boomeramg in VEM_LINEAR; no main rigid mean diagnostic was substituted for the fixed-face test.
The W3/W4 exact-zero requirements come from this brief, not a new tolerance.

For both noncut warpage samples W5 independently executed
`fem.conduction + fem.solid + direct`. Primary and reference manifest PVs are
7.321469728895562e-6 m and 7.271301882477264e-6 m, both finite and positive;
direction deltas are 7.053736696945178e-6 m and 7.041357643120151e-6 m, signs +1/+1.
`abs(primary-reference)/reference = 0.006899431110018192 <= 0.05`;
`_w5_comparison` returns boolean true, not PROVISIONAL. This synthetic reference
never entered a real-board main chain. Cut W5 inapplicability is not a substitute
for these noncut measurements.

Stored checks below are reproduced without reinterpretation. T=true, F=false,
N=allowed null (C8, np1 only), U=driver null due to missing numerical evidence
(incomplete, not passed), dash=not included. In the original package all numerical
checks are **blocked/unrun**, rather than fabricated false measurements.

| Check | Thermal | Warpage | Assembly | Additional noncut | Additional cut |
|---|---|---|---|---|---|
| C1 | T | T | F | T | T |
| C2 | T | T | U | T | T |
| C3 | T | T | U | T | T |
| C4 | T | T | U | T | T |
| C5 | T | T | U | T | T |
| C6 | T | T | U | T | T |
| C7 | T | T | U | T | T |
| C8 | N | N | N | N | N |
| C9 | T | T | F | T | F |
| C10 | T | T | T | T | T |
| W1 | - | T | U | T | T |
| W2 | - | T | U | T | T |
| W3 | - | T | - | T | T |
| W4 | - | T | T | T | T |
| W5 | - | T | - | T | F |
| A1 | - | - | T | - | - |
| A2 | - | - | U | - | - |
| A3 | - | - | F | - | - |

Assembly's import and preview exited 0. A1=true: lid and stiffener present,
welded_interfaces=1, no B-tier defects. Preview reported 32,832 cells and no cut
cells; these are not main-result cells. Measured command order was
import→preview→solve_np1_r1(-9)→solve_np1_r2(-9)→solve_W4(0)→readback_W4(0).
First primary wall/RSS: 431.914529 s / 8,700,288 KiB; second:
397.629704 s / 8,696,112 KiB. Both recorded `status_detail="signal:9"`.
No main step or main readback was produced. The source of SIGKILL is not proven;
this is solver/runtime evidence, not a confirmed out-of-memory diagnosis.
The first failure note begins `solve_np1_r1 exit -9: cell_budget: value=105570
source=derived available_bytes=8886587392`, followed by unchanged diagnostics
`levels=auto(L=3, rule=1)`, `run_config levels=4 n0=10x5 part=serpentine np=1 coarse=50`,
`warning: coarse columns below 64*np`, and
`warning: METIS disabled; using serpentine column partition fallback`.

The unchanged driver applies the no-resource-retry **first-fault stop only to
real primary runs**. This assembly is synthetic: attempts=[], stop_reason=null,
but the scheduled second primary and W4 still ran after the first signal. The
outer CLI loop exited 1 after assembly. This observed synthetic behavior does not
contradict the real-only simulated stop contract, and must not be reported as
synthetic first-fault stopping. W4 wall/RSS was 238.896099 s / 7,442,968 KiB and
its successful result cannot establish primary assembly readiness. A2 and primary
W1/W2 are unmeasured, A3/C9 false.

The cut primary pair and W3/W4 all exited 0, but CLI exit=1 because the unchanged
auxiliary code (`real_case_e2e.py:1515–1517`) appends
`W5: noncut FEM comparison inapplicable to cut input` and skips W5 without
changing its initial false value. The original transitional note also persists:
`W5: not covered under fem_vem: fem_vem 实现未补齐，另开卡补（现有 FEM/direct 对照假定主结果是 FVM）`.
C9 consequently remains false. This is owned by the V&V driver applicability /
completeness path; no expectation, note or assertion was changed on this card.

## Boundary first causes and ownership

Static guards and invalid parameters used only independent generated inputs.
No missing default was filled into a rejected input and no package parameter was
repaired. For absent mechanics / explicit fvm.solid the original `_validate`
accepts a valid explicit gamg configuration, and `_case` selects fvm.solid; the
external exact-mechanics guard rejects both **before launch**. Thus rejection is
an audit safeguard, not a claimed capability of the unchanged driver.

| Probe | Actual first result | Ownership / later stages |
|---|---|---|
| Wrong mechanics case `FEM_VEM.SOLID` | `_validate`: `unsupported mechanics` | Parameter boundary; zero commands |
| Empty input string | `input must be a nonempty path string` | Parameter boundary; zero commands |
| Missing material_map key | `missing required params.material_map` | Parameter boundary; zero commands |
| Missing map file | `material_map does not exist: <absent-file>` | Parameter/path boundary; zero commands |
| Missing materials file | `materials does not exist: <absent-file>` | Parameter/path boundary; zero commands |
| Empty XML file | CLI 1; import 7: `IMPORT_REJECTED: no element found` | Importer; only import command |
| Library lacks fr4_eq | CLI 1; solve_np1_r1 9: `chipcae-solve: material mapping missing: fr4_eq` | Product material lookup; import/preview succeed, no later solve |
| Map value wrong case FR4_EQ | CLI 1; import 7: `IMPORT_REJECTED: layer 'F.Cu' material 'FR4_EQ': must match ^[a-z0-9_-]+$ (lowercase letters, digits, '_' or '-'; no dots, e.g. cu, fr4_eq)` | Importer; no normalization/retry |
| First B-tier candidate (`unsupported.xml`, original helper mapping) | CLI 1; import 9: `MATERIAL_MAPPING_MISSING: 1 layer(s) unmapped: Cu (tried: "copper_base@Cu", "copper_base")` | Mapping fails before tier gate; this input was not repaired |
| Independent B-tier extension on generated helper board | CLI 1; import 6: `IMPORT_CONFIRMATION_REQUIRED: tier B defects require confirmation`; B=1, C=0 | Importer tier gate; no accept-b-tier flag, only import command |
| nx=ny=10000 | CLI 1; preview 14: `cell_budget: requested xy resolution exceeds budget; reduce nx/ny explicitly` | Mesh/preview; no solve |
| Explicit case cell_budget=1 | CLI 1; solve_np1_r1 14: same requested-xy rejection | Case budget differs from preview; preview succeeds, no later solve |

All product boundary runs were admitted at MemAvailable >=4 GiB and load1 <=6;
six initial runs used load1 5.7178–5.8208 and minimum available memory 9,367,996
KiB. The separate B-tier extension used 7,047,548 KiB and load1 5.7217 after an
earlier denied admission. These CLI failures are expected rejection evidence,
not green numerical validations. For solve-stage failures, stop_reason exactly
copies the failed command and attempts=[], with no later run. Import/preview
failures return earlier and stop_reason stays null under the documented schema.

## Deviations, remaining gates and retained artifacts

The existing TDD external build was reused and freshly verified instead of
configuring a second equivalent Release tree. The baseline includes #540's
memory-derived budget behavior and #501's PC-dependent option propagation,
qualifying an existing driver note as described above. Planar laminate support
from #429 (`844cf2e3`, verified ancestor) does not establish via/opening or full
real-board entry acceptance. Runtime OCCT library search setup was necessary.
An outer-loop probe's first draft looked for persistence in its fixture helper's
old output root; its assertion failed before result assessment. The external
harness was corrected to point the helper at the actual CLI output directory,
without changing any product or test assertion. The original failure log is
retained. Resource-denied boundary admissions and the first fixture-generation
loader failure are also retained, not relabelled as passes.

Assembly and cut failures remain red. Their causes and limits above were recorded
and the remaining independent steps continued, as required for an evidence card.
No product/fixture correction, mesh downshift or scope expansion was attempted.
No out-of-scope repository change is required to publish this blocked evidence;
changing the observed behavior needs a separate card. The file allowlist keeps
all new probes external; the commit contains only this evidence index.

Unrun: real-board workloads, package script (including dry-run), Mac, kz16,
product np2/C8, full CTest suite, the old four realcase CTests, and extra product
regressions. `related-tests.sh --name vv-int-rb1-femvem-package-check-v2` returned 1
with `related-tests: none found (run the brief acceptance tests by name)`;
no empty `ctest -R` was invoked. The exact eight acceptance selectors and external
probes above are the relevant checks. Pinned clang-format reports 23.1.5;
`-i` and `--dry-run --Werror` have no applicable C/C++ inputs for this Markdown-only
change and were not applied to Markdown/Python. Exit 77, skips, missing
dependencies, timeouts, unsupported PCs and nonconvergence were never counted as
numerical passes.

The primary mandatory gaps are original-package routing/material/parameter and
geometry closure, failed synthetic assembly primaries, cut W5/C9, and independent
real-board release requirements (entry support, measured budgets and Mac
confirmation). This card does not authorize any of them or remove #497 HOLD.

Retained local evidence is indexed under `$AUDIT`; initial configure/build and
probe sources additionally have a sibling TDD evidence root. Full generated
parameter/run-record trees are external. File hashes below identify the measured
artifacts; no raw data or machine paths are embedded here.

| External artifact | Role | SHA-256 |
|---|---|---|
| `acceptance-eight.log` | Exact eight repository selectors | `19fe2e3ae25fd56d5ef065d8105a623be4e58ba49ec6b9c3027619935467ec01` |
| `package-comparison.json` | Recursive static comparison, path types, material sets | `89230d2bd66f6ccc4e4c76f134cf5d65e29984ef1727d9c0c9b2eb550856d16c` |
| `package-red.log` | Three package failures and integrity finally | `4d82e1c8058792d2548d38c2ddf19dbe859e922c588a86420d944f21af02841e` |
| `femvem-first-fault.log` | Twelve explicit FEM+VEM simulated subcases | `0166deecfaf2d088caa3d270ebbc0c1186b6d39eb0785360fc48eaaa92f3b448` |
| `outer-faults.log` | Eight CLI shell-loop simulated subcases | `bd35cd1d99a6f86d13c951df6fa1c551b36abc54f9f4abf47d37937eaccb5eea` |
| `acceptance-loop.log` | Thermal/warpage/assembly CLI verdicts and admissions | `3f163f69ad55da4b1b8273dd8ff0ba2f42a3edd94c1d6901a41f4c50a99a8514` |
| `samples.log` | Independent noncut/cut CLI verdicts and admissions | `34020b0ea990058bcc0db7e1c74c63d35dbfe136333c6d2a8a3545e7dec8eb39` |
| `measurements.json` | Persisted-record extraction and numerical metrics | `04b7f351dc95fbfce498be10cd40799b354138eff87c170378a9e74ffac661fb` |
| `analysis.log` | Unmodified-gate numerical assertion output | `d13b56944eb4f6891ab54a4bebc63f5d0efabce5d305805852320ed3040e5e09` |
| `boundaries-final.log` | Six product boundary runs plus static guards | `463b6ee59970f4f7b8236205ac09401a385e8c7256c8404705bf8265bb2f2af1` |
| `B-tier-independent-final.log` | Independent B-tier gate measurement | `b22b4cb32b371b053db6a8b20bc76d7efde7b678174fee8750e90fb25c00f84b` |

Final review checks the allowed-file list, staged diff whitespace and sensitive
path exclusion before the documentation commit. Commit identity and full local
artifact locations are recorded in the external handoff summary, not in this
public evidence index.
