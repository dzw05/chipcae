V-INT-12 runs a shared import → preview → FVM solve → readback pipeline for
`thermal`, `warpage` and `assembly`. Repository fixtures are generated or
synthetic; real inputs and all real output records must remain outside Git
worktrees. No real execution is claimed by the tests.

From the repository root, with the build queue wrappers first on PATH:

```sh
cmake -S . -B build-realcase -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-realcase -j2
ctest --test-dir build-realcase --output-on-failure -R '^realcase_real_case_unit$'
ctest --test-dir build-realcase --output-on-failure -R '^realcase_real_case_(thermal|warpage|assembly)$'
ctest --test-dir build-realcase --output-on-failure -L integration -R 'f1130|demo_gate|odbpp|assembly'
ctest --test-dir build-realcase --output-on-failure
```

The unit test needs numpy, but no compiled solver, MPI or CAD backend. HDF5
fixtures and reader checks import h5py when used and skip with `h5py not installed`
if it is unavailable. Parameter, stage-error, exit-status, envelope and data-gate
checks still run, including cell_budget transmission before preview rejection.
The unit CTest entry has the brief's `integration;vv` labels; it is independent
of the backend and is intentionally excluded from the `numerical` label.
It generates valid temporary manifest/VTKHDF/CAELOG1 fixtures. Temporary external
programs exercise the driver's actual subprocess, resource and record handling;
their output provides no evidence of numerical accuracy. The E2Es use a 4 by 4,
level-zero mesh, two serial runs and one two-rank run when MPI is available.
Assembly generates a lid and ring, imports the board to discover its attachment
layer, and checks box regions and material names from the exported ID table.
The importer writes `import_report.json` beside `stack.json`; `--report` selects
the separate `defects.json` output. A1 reads `import_report.json`.

The CLI accepts only these options:

```sh
python3 tools/vv/real_case_e2e.py thermal --params params.json --source-root . --out-root local-runs --np 1 2 --repeat 2
```

Select `warpage` or `assembly` in place of `thermal`. `--source-root` defaults to
the module's repository. CLI input paths are relative to params.json; library
calls resolve relative input paths from the current directory. Assembly's board,
map, material library and STEP references are relative to assembly.json and are
copied into the run's inputs dependency tree. Assembly import and solve use the
same parsed material content. A separate params library must match it exactly
by material ID, independently of list order. Approximate parts, including
parts_from_step bodies, mark the materials provenance illustrative.

Set `CHIPCAE_IMPORT_EXE`, `CHIPCAE_PREVIEW_EXE` and `CHIPCAE_SOLVE_EXE` to the
current build's executables. Thermal/warpage also resolve the corresponding
command names from PATH. Set `CHIPCAE_MPIEXEC` for a specific MPI launcher;
otherwise mpiexec/mpirun is discovered on PATH. CTest supplies current-build
executable paths under the brief's feature condition and supplies
`SP4_FIXTURE_GENERATOR` when that target exists.
Rank selections include the serial baseline: `--np 1` or `--np 1 2`.
The baseline supplies the reported QoIs and repeat check; the pair also runs C8.

Required params are case_id, data_class (synthetic/real), input, material_map,
materials (path or null) and mesh (nx, ny, levels, max_ratio,
min_elems_per_layer). Assembly keeps material_map in its document, so the params
entry may be null. Optional cell_budget must be an integer >= 1 and passes
through unchanged; omission keeps the solver's default. Loads, constraints,
linear settings and T_ref are preserved when supplied. Defaults are the
F-1130 thermal loads, Rigid321, Jacobi with rtol=1e-12, T_ref=298.15 and a
3600-second process timeout. Copper polygon sidecars remain intact for FVM.

| Checks | Applicability |
|---|---|
| C1–C10 | All three kinds; every primary run is checked |
| C7 | Exact deterministic digest equality across serial repeats |
| C8 | Serial/two-rank mesh, partition and QoI agreement; null without MPI |
| W1/W2 | Warpage and assembly when W is ready |
| W3 | Separate synthetic warpage run with exactly zero fixed-bottom U |
| W4 | Separate synthetic warpage/assembly run; valid FVM thermal/solid checks, uniform T_ref fields/summary and exactly zero U/warpage |
| W5 | Synthetic noncut warpage FEM comparison, relative difference <= 0.05 |
| A1/A2/A3 | Assembly bodies/weld count/defects, material membership and applicable check results |
| B1 | Thermal and warpage (single board): board orientation verified; `import_layers.json` `warnings` without `ORIENTATION_UNVERIFIED`; an unverified orientation or a missing, unreadable or malformed layer report fails |

A3 aggregates the finalized common, assembly and applicable mechanical checks.
An evaluated failure, including C9 or C10, makes A3 false. Required checks
interrupted by dependencies leave A3 null; explicitly allowed nulls such as C8
without MPI do not prevent A3 from passing. W3 and W5 remain excluded.

Thresholds are unchanged: 1e-8 K temperature tolerance, 1e-8 parallel relative
error, 1e-9 energy imbalance, exact repeat hashes and exact W3/W4 zeros.
V-INT-12 requires W5 to compare synthetic noncut warpage with an independent
FEM run: abs(FVM warpage_pv - FEM warpage_pv) / FEM warpage_pv <= 0.05, with
a positive FEM reference. This is the prescribed 5% acceptance bound.
Vertex temperature overshoot and recomputed vertex warpage are diagnostics.
C6 always checks the summary temperature upper bound; it also checks the cell
minimum when the optional T_cell field is available.
Digests use mesh SHA, the ordered three-QoI whitelist as float.hex, final
per-field iterations/residuals, and little-endian contiguous array values from
every dataset in the top-level VTKHDF blocks, including counts, FieldData and
nested surface topology. Variable-length strings use fixed-width byte arrays
sized from their values before hashing. Assembly links, reserved fields, attributes,
timing, logs, paths and file bytes are excluded. Raw file SHA values are recorded
separately. Exported material IDs are one-based indices into material_names;
material-library ordering never defines them.

| Exit | Meaning |
|---|---|
| 0 | All applicable evaluated checks pass |
| 1 | An evaluated check fails or a pipeline/driver error occurs |
| 2 | Invalid CLI/params or forbidden real output destination; no pipeline starts |
| 77 | Dependency unavailable, with nonempty item-specific reasons |

Evaluated failures take precedence over dependency status. Only assembly solve
13 is a dependency interruption. Missing MPI leaves C8 null without failing.
Each invocation allocates a new directory, writes run_record.json/md, result.json,
cmd.txt and individual stdout/stderr logs, and returns the finalized record.
Commands carry per-process monotonic wall time and wait4 RSS. A watchdog kills
the process group on timeout. A real solve timeout/signal retries once with
halved nx/ny in separate inputs/output directories; the invocation still fails.
Synthetic inputs never receive that retry.
Host memory comes from MemTotal on Linux and `sysctl -n hw.memsize` on macOS,
converted to KiB. An unavailable or invalid probe remains explicit missing data.

`run_record.json` uses `chipcae.vv_real_case_run/0.2`. Every `commands[]` entry
must contain both case-sensitive keys `bytes_in` and `bytes_out`, each a
nonnegative JSON integer or `null`. Booleans, fractions, negative values,
strings and nonfinite numbers are invalid. The writer validates the exact 0.2
schema and these fields before number sanitization or persistence. A malformed
writer record raises `RuntimeError` as an internal driver error (CLI exit 1),
without writing `run_record.json`. This is an exception to normal invocation
persistence. Version 0.1 records lack the byte keys; readers must not classify
their absence in 0.1 as missing data. The driver's completeness reader explicitly
dispatches on the schema: 0.1 ignores byte fields, while 0.2 reports absent or
null applicable byte fields in `missing[]` and exempts inapplicable byte fields.
A missing or unsupported reader schema raises `RuntimeError`. Other record
fields and missing-data rules stay the same.

| Stage | Applicable byte field | Collection |
|---|---|---|
| `import` | `bytes_in` | Copied input files and dependencies, before launch; generated JSON excluded |
| `solve_<stage>` | `bytes_out` | I6 manifest plus all step targets after a successful solve |
| `readback_<stage>` | `bytes_in` | The paired solve's same I6 byte snapshot |
| Other stages | Neither | Both fields remain `null` |

Inapplicable byte fields remain `null` and are exempt from `missing[]`.
Applicable unavailable values remain `null` with their exact indexed paths in
`missing[]`. A failed solve keeps `bytes_out=null` and starts no readback.
Even when a failed solve leaves residual I6 artifacts in its output directory, `bytes_out` remains `null`; residual bytes are not recorded as measured.
Each successful solve/readback pair samples I6 exactly once, before readback
starts, and shares that integer or `null` between the two command records.
The I6 total uses regular-file stat sizes for the manifest and unique resolved
step targets. Zero-byte regular files count as integer 0. Byte counts, wall
time and RSS are recorded without performance thresholds.

Readiness requires the upstream fvm_pipeline.cpp for T, elastic.hpp and removal
of the thermal-only marker for W, and T plus geometry=ON for A. Assembly checks
only the nearest capability file ascending from the resolved import executable;
it never borrows another build's capabilities. Assembly evaluates W separately.
All cases retain the required thermal and mech physics declarations. Before W
is ready, the thermal-only solver stage supplies temperature results; the
driver omits mechanical checks, auxiliary runs and mechanical result QoIs.
An unavailable E2E prints `SKIP: <kind> upstream not merged: <reason>
(NEEDS-ATTENTION)` and returns 77 before generating inputs. A missing actual
welded_interfaces count fails A1; it is never synthesized or converted to 77.

`result.json` uses the `chipcae.vv_result/0.2` schema and the existing
data-class checker. Dependency interruptions use its `skip` verdict; the
`needs_attention` verdict, item-specific reasons and exit code 77 remain in
`run_record.json`. The result notes also retain those reasons. The v0.2
reference categories cannot describe `无解析解（物理合理性检查）`, so reference is
null and that description is retained in notes. No new category is assigned
to a physical check. Real results still receive the exact D03 local-only
diagnostic. These metadata values are also accepted by the v0.2 exporter.

The following conservative specification deviations are explicit:

- Omitted --out-root allocates a persistent temporary root. Rejected real
  destinations receive no files; their usage record goes to a temporary root
  outside Git. The CLI prints the output directory; that runtime location is
  kept outside the returned and persisted run record.
- Unknown source commits remain unknown; C10 cannot be claimed for that schema
  conflict, and a completed pipeline fails rather than inventing a SHA.
- C9 excludes normal null status_detail, inapplicable sections, absent optional
  T_cell extrema and explicitly explained unavailable displacement diagnostics.
  Dependency-interrupted C1/C9 stay null. Other missing required data fails C9.
  Null C6/W3/W5 require a note prefixed by that check and an explicit pending
  bound, inapplicable/undefined comparison or real-result diagnostic reason.
  A check-name mention or failure note alone does not explain a missing result.
- C6 is null with a pending-bound note for custom loads or a body source. C8
  accepts identical zeros; an unequal zero-denominator comparison stays null
  with a pending-bound note. No new numerical tolerance is assigned.
- The decoder retains the validated event prefix at a damaged tail, including
  bad tail magic, without scanning ahead. Invalid initial magic is an error.
- Noncut DoFs are derived as 1 thermal / 3 mechanical unknowns per active volume; void cells are excluded.
  Current cut exporter polyhedron counts do not establish independent merged
  FVM unknown counts; cut-case DoFs remain missing until that contract exists.
- The local digest implements V-INT-10 while its module is absent; reuse the
  shared module when it becomes available. Real executions remain pending until
  the required upstream features merge.

## fem_vem 模式

参数 JSON 可选 `mechanics: "fem_vem.solid"`；缺省为 `"fvm.solid"`。
该模式保持热 physics 为 `fvm.conduction`，力学为 `fem_vem.solid`，
要求显式 `linear.preconditioner` 取 `pmg_colagg`、`gamg` 或 `boomeramg`，
约束只接受 `{"rigid":"3-2-1"}`。`linear.rtol`、`max_iter` 若给出仍须为正；
产品不读取这两个 case 值（`product_thermoelastic.cpp:61-62`），驱动在 notes
说明这一点，记录的 `rtol` 仍是 case 声明值（缺省 `1e-12`）。

C2 保留 schema、QoI、THERMAL_ONLY 和 hex/cut 必需数据集检查。
温度方法仍须为 `FVM cell centers`；位移方法须为 `Hex27/prism point DOFs`；
翘曲方法须完整匹配
`Hex27 Q2 \+ prism VEM k=[0-9]+ top point DOFs; least-squares plane removal`。
W1 还要求明确的 kind-18、solver 为 `fem_vem.solid` 的残差事件。
事件单独缺失或 solver 错误影响 W1/C1；C2 保持对方法和结果数据的检查。
力学 readiness 检查 pipeline 与 `solvers/fem/src/product_thermoelastic.cpp`，
不依赖 FVM elastic header 或 pipeline 的 THERMAL_ONLY 标记。

每次主运行的 C1 要求恰好一条 rank=0、level=1、kind-20 的 `VEM_LINEAR`
JSON 对象，包含 `reason`、`residual_norm`、`rhs_norm`、`pc_requested`、`pc_used`。
要求有限的有效数值、`reason > 0`、`rhs_norm > 0`、
真残差比 `residual_norm/rhs_norm <= 1e-12`、力学残差事件 `iterations <= 500`，
且 case、requested、used 三者预条件子一致并属于允许集合。边界相等及零迭代可通过。
零右端不在本门范围。缺失、重复、损坏日志或必需事件缺失均失败；
一次主运行失败不会被后续成功覆盖。
若产品非零退出且只留下空结果 manifest，驱动保持 C1 为 false、整体为
`fail`（exit_code 1）；依赖结果的检查保持未测或失败，不从空结果生成 QoI，
也不以 case 声明值补造有效求解器诊断。

热场要求恰好一条同 rank/level/kind 的 `FVM_LINEAR` thermal 记录，
有效 `pc` 须为 `gamg`，`its`、`residual` 保留作诊断；热双精度残差不设阈值，
收敛仍由产品退出码兜底。solver 条目按 physics 顺序分别记录热场有效 `pc`
与力学有效 `pc_used`；iterations 来自各自残差事件，热 final_residual 来自事件，
力学 final_residual 来自日志真范数比。缺失的有效值保持缺失，并使 C1/C9 失败，
其他独立可用值仍记录。热 DoFs 沿用既有规则及 cut-case 不确定性；
力学 DoFs 为 hex/cut 的 `PointData/U` 行数总和乘 3，**不是产品内部自由度数**。

沿用既有的 `mechanical_qoi_eligible` 记录字段：主运行完成结果收集时，根据力学
readiness 与 W1 设置该布尔值，并持久化到 `run_record.json`；只有为 true 时，
`result.json` 才包含可用的 `warpage_pv` 与 `U_mag_max`。它独立于 C1 收敛门，
因此 C1 失败不抹去已经验证方法串与力学事件的 QoI；提前退出且未收集结果时不补造该字段。

warpage 适用检查为 C1–C10 与 W1–W5，与 FVM 模式逐项相同；assembly 保留 A1/A2/A3，并按力学
readiness 添加 W1/W2/W4。合成 warpage 主运行后按 W3、W4、W5 顺序各运行一次 np1 变体；
assembly 仍只运行 W4。W3 深拷贝主 case，将 constraints 替换为
`{"fixed":[{"target":"face:zmin"}]}`，并显式使用 `boomeramg`；热物理、
`fem_vem.solid`、`x-vem-order` 与其他字段保持不变。沿用原检查器，要求所有最小 z
点的三个位移分量精确等于零，包含 `-0.0`，不使用容差。

W4 沿用均匀 T_ref 的温度门（逐点误差不超过 4 ULP）与精确零位移断言，
不调用主运行的线性收敛门。
W5 在无切割且主 np1_r1 可用时，深拷贝主 case，将热物理改为 `fem.conduction`、
力学改为 `fem.solid`，删除顶层 `x-vem-order`，预条件子改为 `direct`。
物理 id、温度引用、约束、载荷、网格与其他求解设置保留。参考 PV 来自该独立 FEM
运行的 manifest；主、参考 PV 必须有限且严格为正，顶面中心相对四角的方向符号必须
相同且非零，并满足 `abs(primary_pv-reference_pv)/reference_pv <= 0.05`。
有效 fem_vem 方法串直接得到 Boolean 判定，不使用 FVM 的 PROVISIONAL 分支。

W3/W5 从初始化起为 false；真正判出 true/false 后只删除对应的
`not covered under fem_vem` 过渡 note，失败仍追加原有 auxiliary assertion failed note。
输入校验、就绪、依赖、import/preview 提前退出，或变体产品/读回失败时，未判定检查保留
false 与过渡 notes；产品失败还使 C1 为 false 并保留 stderr 摘录。
缺失主 np1_r1 时不运行 W3/W5；切割输入不运行 W5，保留 false、过渡 note 与原有不适用说明。
真实输入按架构师确认的口径不启动辅助变体。主 np1_r1 可用时，W3 采用
`_check_w3(primary, constraints)` 的返回值；rigid 3-2-1 下为 null，并附
`W3: Rigid321 mean diagnostic only, tolerance 待定`。W5 显式设为 null，并附
`W5: FEM comparison is a synthetic noncut assertion; real result diagnostic only`。
此时仅删除 W3/W5 对应的过渡 notes，带说明的 null 沿用既有 C9 缺失项豁免。
主结果缺失或提前退出时仍保留 false 与过渡 notes。合成切割输入的 W5 保持上述
false 口径；未新增 null 或 C9 豁免。
所有适用检查通过时整体为 `pass`（exit_code 0），任一为 false 时为 `fail`
（exit_code 1；输入用法错误保留 exit_code 2）。
所有新记录保留 0.2 schema；FVM 记录及其检查适用性不变。FEM/VEM 契约变更
须经契约所有者会签。
输出点 DoF 口径仍需 INT/vv 会签。

仓内手写合成夹具及边界回归通过既有单元 CTest 运行：

```sh
ctest --test-dir <Release构建目录> --output-on-failure -R '^realcase_real_case_unit$'
```
