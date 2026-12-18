# 应用缺省预算：第 0 步影响盘点

状态为 `BRIEF-CHANGE-REQUEST`。在 `c78c3a2d` 上以 `origin/main` 的
`67cc5c53` 为只读基线复核。10:43 的裁定已覆盖原六处，11:17 的补充裁定已覆盖
FVM 输入快照调用和该测试的环境。以下三项固定值和三项跨进程字节比较仍未获准
固定输入。按第 0 步暂停实施，保留原断言、金标和此前的失败验收。

## 1. 仍依赖缺省预算的冻结测试

新版验收 `tests/integration/mesh_p1/memory_budget.cpp:238–276` 固定可用内存为
8 GiB，要求无显式预算时准入 51,200 格。I24 的普通预览预算只取决于可用内存和
默认模型。在同样的 8 GiB 输入下，以下普通预览不可能同时得到 50,000。
该结论直接来自断言，不依赖尚未测量的模型系数。

| CTest 与源码（相对 `tests/`） | 判定与依据 |
| --- | --- |
| `mesh_realcase_assembly_hierarchy_padding`，`integration/mesh_p1/realcase_assembly_hierarchy_padding.cpp:195–240` | 受影响。未给预算。区域加密令平面达到 80×40。`nz=15` 要求 48,000 格且成功事件和内嵌消息的预算都等于 50,000。`nz=16` 恰好 51,200 格，无需补齐，旧断言要求退出 4 和精确的 `HIERARCHY_INVALID`。新预算使原拒绝条件不再成立。该文件的库层断言仍使用原默认值。 |
| `mesh_plan_z_symmetric_grading`，`integration/mesh_p1/plan_z_symmetric_grading.cpp:584–587,626–634,710–711` | 受影响。未给预算。合成装配及启用 ECAD 时的独立板均要求成功事件与内嵌消息的 `cell_budget` 为 50,000。未启用 ECAD 时，独立板走铜数据错误分支，装配仍检查成功事件。 |
| `import_cli_layer_ratio`，`integration/import_cli/layer_ratio.py:160–175,284–285,322–323` | 受影响。#538 中的 `test_real_board_exports` 和 `test_real_assembly_preserves_core_mode_and_budget` 共用未传预算的预览命令，分别对 160 格和 38,400 格的成功事件及内嵌消息断言 50,000。仅在 ECAD 开启时注册，本地关闭该选项无法覆盖这项检查。 |

## 2. 跨进程字节比较

以下用例未写死 50,000，但多次独立预览时，可用内存会波动。
预算整数跨过取整边界会改变成功事件。即使整数不变，可用字节数变化也会改变 stderr。
这是可复现性风险，尚无新实现运行结果。

| CTest 与源码（相对 `tests/`） | 判定与依据 |
| --- | --- |
| `k1_coarse_eq_cap_preview`，`integration/mesh_p1/coarse_eq_cap.cpp:239–255,285–289` | 受影响。`preview_cap_default_value_identical` 仅显式指定粗层上限，两个子进程均未传单元预算，逐字节比较整个 stdout。 |
| `preview_event_stream`，`unit/region_ls/test_preview_event_stream.py:111–123,148–188` | 受影响。`test_stdout_unchanged_without_option` 跨进程比较 stdout 和 stderr，`test_mixed_stdout_launcher` 与缓存的串行结果逐字节比较事件文件。 |
| `preview_copper_role`，`unit/region_ls/test_preview_copper_role.py:105–143,188–198` | 受影响。`test_metal_default_bytewise` 比较两次预览的整行成功事件。这里的显式参数是铜角色和方向，未指定单元预算。 |

基线源码和已生成的预览测试注册中均未找到 `CHIPCAE_AVAILABLE_MEMORY_BYTES`。
建议另批在上述 CTest 注册中固定一个经实测模型验证会得到 50,000 的正整数字节值，
保留全部原断言。也可在需保持历史边界的调用中显式传 `--cell-budget 50000`。
这些注册分布在 `tests/integration/mesh_p1`、`tests/integration/import_cli` 和
`tests/unit/region_ls`。现有授权只允许在第一个目录追加新验收目标和测试。
单次在本地 shell 中覆盖环境无法保证其他机器的注册行为。新验收仍须独立使用 8 GiB。

## 3. 其他检查及日志边界

- `test_mesh_hash_preview_np.py` 和 `mesh_digest.py` 比较的是网格摘要。
  后者显式从网格尺寸、节点和连通性构造 SHA-256 输入，未包含预算字段。
  `test_preview_copper_area.py` 的 MPI 比较限于铜面积和网格摘要。
  这些断言不直接依赖预算数值，未显式给预算的冻结调用仍需按 E1 统一固定环境。
- `test_real_case_unit.py:1696,2741–2794` 由合成替身控制拒绝，测试的是透传与省略，
  不依赖真实应用的缺省值。`test_n8_geometry.py` 的预览和求解均显式给预算。
- `n8_thickness_cli_evidence.cpp:105–113,123,425–430` 显式给预算，但对无效分级
  的 stderr 做整串比较。`test_fvm_case_e2e.py:469,628,655,664` 也精确比较输入
  错误文本。后续实现须注意成功留痕的时机，避免在输入校验失败前追加诊断。
- 11:17 补充裁定只允许在快照测试调用中给四个原本缺省的算例显式传 50,000，
  保留 `custom` 的 12,345，并只给 `fvm_fvm_case_e2e` 固定环境。快照本身保持原样。

## 历史盘点（`c78c3a2d`，FVM 阻塞已由 11:17 裁定解除）

恢复基线为 `4bf94dae`，保留 `de39a311`（失败验收）、`733b1713`（原盘点），
并已合入后续 main。10:43 的 `cell-budget-frozen-tests-1043.md` 仅授权三个文件中的
指定六处用例；以下 FVM 快照和注册均未在授权范围内。

| 文件及用例 | 判定及证据 |
| --- | --- |
| `tests/integration/fvm_case_e2e/test_fvm_case_e2e.py:436`，`test_fem_public_inputs_match_prechange_snapshots` | 受影响。`:22–37` 的 `snapshot_cases()` 生成 `default`、`sources`、`solid`、`copper` 时均未给 `mesh.cell_budget`；`:445` 逐项精确比较整个真实 `load_inputs` 输出结构。只有 `custom` 显式给 12345，不受影响。 |
| `tests/integration/fvm_case_e2e/fvm_case_util.py:1605`，`FEM_SNAPSHOTS` | 四个冻结快照分别在 `:1620,1865,1976,2078` 固定 `grid.cell_budget=50000`。`:709–732` 的生成器没有显式预算；`:819–823` 的 `probe()` 调用真实输入库探针；`:776–815` 的子进程继承环境，没有内存覆盖。不能把这些快照误判为已显式写预算的算例。 |
| `tests/integration/fvm_case_e2e/CMakeLists.txt` | `:84` 的生成探针输出 `x.grid.cell_budget`；`:1,189–204` 注册和追加环境均未设置 `CHIPCAE_AVAILABLE_MEMORY_BYTES`。自动注册器只设置源码/构建目录。需要在此固定测试内存才能保留快照，而该文件不在可改清单内。 |

这不是推测网格摘要可能变化：冻结值直接包含预算字段。8 GiB 下新验收要求默认预算
足以准入 51,200 格；相同 resolver 的真实 `load_inputs` 输出因此不能继续等于上述
50,000 快照。仅在本轮 CTest 外部设置低内存不能修复已提交测试在 CI/其他机器上的
可复现性，也不能充当 E1 完成证据。不能通过按求解族分支保留旧默认、修改探针输出、
放宽比较或删除断言绕过契约。

`BLOCKED-OUT-OF-SCOPE: tests/integration/fvm_case_e2e/CMakeLists.txt fvm_fvm_case_e2e 未固定内存；真实 load_inputs 的四个冻结 grid.cell_budget=50000 快照会随新默认改变，保留快照需范围外注册环境变更。`

本轮停止在第 0 步。未迁移获批六处、未修改产品行为、未测 RSS/拟合系数、未开展粗层
测量或 K9 运行；默认模型仍是测试占位值。此前启动的构建等待自然结束，不取消共享
队列任务。恢复验收仅运行四个测试名，结果仍为 0 通过、4 失败、0 跳过（缺功能 RED），
不把它们标绿。全量 CTest 按用户要求留给 CI。

## 原盘点记录（733b1713，历史状态）

本次检查基于 `de39a311b2d6acb437e61b656809c31bd3a4d076`，其父提交与当前
`origin/main` 均为 `ccf4c2be732831d97ab966182d9a8b254094d171`。brief 指定的
`fca9cc12` 之后已有 #535；本卡没有重置或迁移基线。`de39a311` 只添加了失败验收测试、
冻结 API 和最小编译桩；默认模型仍是未测量的占位值，不能作为产品内存系数。

### 原已确认的阻塞项（现已获 10:43 裁定）

以下断言已在当前源码核对。按 brief 第 0 步，发现任意一项就必须停止实施；因此此表是
已确认清单，不宣称已完成所有调用、CI 与冻结数据的全量盘点。

| 文件及用例 | 判定及证据 | 所需裁定 |
| --- | --- | --- |
| `tests/unit/region_ls/test_preview_mesh_params.py`：`test_success_key_order` | 受影响。default 分支没有显式预算，对有效参数 JSON 和成功摘要均精确断言 `cell_budget == 50000`。 | 批准确定性的测试环境固定方式，或另行批准期望迁移。 |
| 同文件：`test_budget_default_rejects` | 受影响。无显式预算，以 `60×60` 和 15 层请求断言退出 14 及 `cell_budget` 错误前缀。推导预算可能准入。 | 同上。 |
| 同文件：`test_defaults_unchanged` | 受影响。无显式预算与显式 50000 的全部成功摘要字段逐项相等，并精确断言缺省为 50000。 | 同上。 |
| `tests/integration/mesh_p1/preview.cpp`：`tiny cell budget` | 受影响。未给显式预算，要求至少 50001 格，并断言退出 14。 | 同上；该目录 CMake 目前只允许末尾追加新测试，不能自行迁移既有注册。 |
| `tests/unit/region_ls/test_preview_layer_kz.py`：`test_board_default_budget_rejects` | 受影响。未给显式预算，请求 `56×44×60`，断言退出 14、`cell_budget` 前缀和 `kz_min=4`。 | 批准确定性的测试环境固定方式，或另行批准期望迁移。 |
| 同文件：`test_legacy_baseline_bytes` | 必然受影响。整个 stderr 与 `BASE_STDERR` 逐字节比较；该常量没有 I24 要求新增的 `cell_budget: value=… source=… available_bytes=…` 日志行。即使固定内存使预算仍为 50000，字节比较也会失败。 | 单独裁定日志与冻结 stderr 的迁移方式，并授权相应文件；固定内存不能解决此项。 |

已有 `cell-budget-memory-derived-0926.md` 裁定允许程序默认预算按内存推导，但明确保留
“冻结测试/金标如受影响仍须单独报批”。本次未找到上述测试迁移的后续书面裁定。
未修改任何测试、golden、注册或应用行为，也未通过省略规定日志规避冲突。

### 原其他已检查项与剩余盘点

| 项目 | 当前结论 |
| --- | --- |
| `tests/solve/test_n8_geometry.py` | 预算断言不受影响：预览显式传 `--cell-budget`，求解生成的 case 显式写 `mesh.cell_budget`。 |
| `tests/integration/mesh_p1/preview_thickness_levels.cpp` | 预算断言不受影响：应用命令显式给预算。 |
| `tests/unit/region_ls/test_mesh_hash_preview_np.py`、`tests/integration/mesh_p1/mesh_digest.py` | 比较网格摘要，不是包含预算字段的 JSON 哈希；但应用调用未给预算，I24 E1 仍要求固定环境，不能据此宣称机器无关。 |
| `tests/integration/mesh_p1/coarse_eq_cap.cpp` | 库测试显式设置预算；预览调用未给预算，仍须按 E1 盘点并裁定环境固定。 |
| `tests/integration/fvm_case_e2e/fvm_case_util.py` | 已核对的生成器显式写预算；尚未逐一展开全部调用方、注册及 CI，不能认定整个目录不受影响。 |
| 其他冻结测试、golden、CI | 全量盘点未完成；发现上述阻塞后按第 0 步停止，不把局部检查当成全部通过。 |

### 测量与产品限制

第 0 步未放行，未开始三个规模的 preview/FVM/力学 RSS 测量、模型拟合或粗层直接解阶段
测量；没有实测系数、残差、余量表或建议粗层上限。不得将测试占位模型称为拟合模型。
既有 `rb1-step-memory-profile/result.md` 报告没有复现 1177 MiB，未运行求解，并指出
`56×44×15` 实际为 36960；该报告不能充当本卡要求的三档求解测量。

桌面端 `desktop/document/CaseDocument.cpp` 仍显式写 50000，属于本卡禁止修改范围；
未来完成应用缺省推导也不会改变这类显式预算。库层预算和 `coarse_eq_cap` 默认值仍为 50000。

### 原恢复实施所需变更（历史记录）

`BRIEF-CHANGE-REQUEST`：请首席先书面裁定上述预算断言的环境固定方式及 stderr 冻结
断言的迁移方式，并调整允许文件或分派前置修复。环境固定应保留所有既有断言；stderr
迁移不能由本卡自行选择，也不能以关闭必需日志代替。基线使用 `ccf4c2be` 也需明确。
裁定后继续完成全量 E1 盘点，再执行测量、实现与相关测试。

本次仅新增本盘点文档；未运行构建、CTest 或 K9 复核，没有新增通过证据。此前测试提交的
RED 结果保持原状。全量 CTest 留给 CI，遵循本次用户的相关测试运行限制。
