# #483 合成装配隔离取证与主线回归

**HOLD 保持。真实板、Mac 未验证。** 2026-12-17 在同一 Linux box 的干净 Release 构建上，A 夹具中的重复 copper 阻断了装配。P1 的标签轮装配及三次专跑均通过。两端标签命令仍均退出 8，保留既有的事件断言失败及两项跳过。

| 实测范围 | A | P1 | 变化 |
| --- | --- | --- | --- |
| vv（只排除两个指定 kind） | 34 Passed / 2 Failed / 2 Skipped | 35 Passed / 1 Failed / 2 Skipped | 仅装配 Failed → Passed |
| realcase_real_case_unit 专跑 | Passed，151 项 | Passed，161 项 | 增加 10 个单测，注册名不变 |
| realcase_real_case_assembly 专跑 | 3 次 Failed | 3 次 Passed | 3 次转绿 |
| M3 四项专跑 | 4 Passed | 4 Passed | 无退化 |

独立主线 M 三次均 Failed。导入成功，预览返回 HIERARCHY_INVALID，未进入求解。M 单列，不用于 #483 归因。红项按修订简报保留，文档交付不等同于 HRV 通过。

[逐名结果与异常](#results) · [逐轮装配和数值](#runs) · [身份与差异](#identity) · [环境与采集](#environment) · [资源、命令和注册原文](#commands) · [观察与缺口](#limits)

<a id="results"></a>

## 注册断言与比较范围（实测）

A 和 P1 的 Nall 各 40 名，Nfilter 各 38 名。两端同轮同名，Nall 减 Nfilter 均恰为 realcase_real_case_thermal 与 realcase_real_case_warpage，反向差集为空。Npair 各恰为 unit 和 assembly 两名，Nm3 各恰为指定四名。M 仅 Nasm 一名。无追加排除或 -LE。

单元计数见 `{A,P1}/logs/unit/Testing/LastTest.log:12–14`。标签内的 unit 是独立的一次运行。单元的模拟输出和 SKIP 字样不作为实跑装配或其它 CTest 的判据。

## A 与 P1 按测试全名对照（实测）

按两端注册名并集逐项比。Passed 变坏、原名消失、新名未 Passed 均列退化。缺注册和 NotRun 区分记录。保留退出 77、Skipped、Timeout 及其原因，只有实跑 Passed 计通过。日志列的两数依次定位 A、P1 同轮 out 的行号。相同测试不同轮分别记账。

### vv 标签轮

| 测试全名 | A 状态 | P1 状态 | 变化 | 日志定位 | 归属模块及依据 |
| --- | --- | --- | --- | --- | --- |
| `bimetal_fem_vem_timoshenko` | Passed | Passed | 保持通过 | `vv/out:34 / 34` | INT / M3 数值集成 |
| `bimetal_timoshenko` | Passed | Passed | 保持通过 | `vv/out:30 / 30` | INT / M3 数值集成 |
| `cutbim_cut_bimetal` | Passed | Passed | 保持通过 | `vv/out:40 / 40` | INT / M3 数值集成 |
| `error_report_residual_multiplicative` | Passed | Passed | 保持通过 | `vv/out:22 / 22` | INT vv 工具注册 |
| `error_report_sidecar_negative` | Passed | Passed | 保持通过 | `vv/out:28 / 28` | INT vv 工具注册 |
| `f1130_uncut_cli_e2e` | Passed | Passed | 保持通过 | `vv/out:36 / 36` | INT / M3 数值集成 |
| `f1130_uncut_cli_records` | Passed | Passed | 保持通过 | `vv/out:38 / 38` | INT vv 工具注册 |
| `field_compare_fem_fvm` | Failed | Failed | 既有红 | `vv/out:52 / 50` | INT / M3 事件断言 |
| `field_compare_outline_bbox` | Skipped | Skipped | 既有跳过 | `vv/out:66 / 66` | M3 column_gmg |
| `field_compare_ranks` | Passed | Passed | 保持通过 | `vv/out:68 / 68` | INT / M3 数值集成 |
| `field_compare_unit` | Passed | Passed | 保持通过 | `vv/out:74 / 74` | INT 场比较 |
| `gci_ref_closed_form_vs_iterative` | Passed | Passed | 保持通过 | `vv/out:10 / 10` | INT GCI 参考 |
| `gci_ref_failure_branches` | Passed | Passed | 保持通过 | `vv/out:20 / 20` | INT GCI 参考 |
| `gci_ref_literature` | Passed | Passed | 保持通过 | `vv/out:8 / 8` | INT GCI 参考 |
| `gci_ref_p_gates_b156159f` | Passed | Passed | 保持通过 | `vv/out:16 / 16` | INT GCI 参考 |
| `gci_ref_poisson_mms` | Passed | Passed | 保持通过 | `vv/out:14 / 14` | INT GCI 参考 |
| `gci_ref_power_law_mms` | Passed | Passed | 保持通过 | `vv/out:12 / 12` | INT GCI 参考 |
| `odbcli_odbpp_cli_e2e` | Passed | Passed | 保持通过 | `vv/out:72 / 72` | M1 / INT 导入读回 |
| `real_case_crosscheck_cli` | Passed | Passed | 保持通过 | `vv/out:125 / 78` | INT 交叉检查驱动 |
| `real_case_crosscheck_gci` | Passed | Passed | 保持通过 | `vv/out:76 / 76` | INT 交叉检查驱动 |
| `realcase_real_case_assembly` | Failed | Passed | 转绿 | `vv/out:78 / 89` | INT 装配夹具与驱动 |
| `realcase_real_case_unit` | Passed | Passed | 保持通过 | `vv/out:134 / 80` | INT 装配夹具与驱动 |
| `synth_board_gen_errors` | Passed | Passed | 保持通过 | `vv/out:131 / 86` | INT 合成夹具 |
| `synth_board_gen_geometry` | Passed | Passed | 保持通过 | `vv/out:127 / 82` | M2 / INT 几何网格 |
| `synth_board_gen_import_readback` | Passed | Passed | 保持通过 | `vv/out:133 / 88` | M1 / INT 导入读回 |
| `synth_board_gen_params_table` | Passed | Passed | 保持通过 | `vv/out:129 / 84` | INT 合成夹具 |
| `vv_ctest_skip_audit_unit` | Passed | Passed | 保持通过 | `vv/out:18 / 18` | INT vv 工具注册 |
| `vv_f1130_rehearsal_unit` | Passed | Passed | 保持通过 | `vv/out:4 / 4` | INT vv 工具注册 |
| `vv_fvm_warpage_scheme_a_unit` | Passed | Passed | 保持通过 | `vv/out:70 / 70` | INT 方案单测 |
| `vv_mac_highmem_accept_unit` | Passed | Passed | 保持通过 | `vv/out:24 / 24` | INT vv 工具注册 |
| `vv_n21_ci_ledger_unit` | Passed | Passed | 保持通过 | `vv/out:6 / 6` | INT vv 工具注册 |
| `vv_q2ref_cli` | Passed | Passed | 保持通过 | `vv/out:50 / 64` | INT 参考解驱动 |
| `vv_q2ref_mesh_errors` | Passed | Passed | 保持通过 | `vv/out:42 / 42` | M2 / INT 几何网格 |
| `vv_q2ref_point_exact` | Passed | Passed | 保持通过 | `vv/out:44 / 44` | INT 参考解驱动 |
| `vv_q2ref_richardson_dual` | Passed | Passed | 保持通过 | `vv/out:46 / 46` | INT 参考解驱动 |
| `vv_q2ref_same_point_pv` | Passed | Passed | 保持通过 | `vv/out:48 / 48` | INT 参考解驱动 |
| `vvccx_reference_json` | Passed | Passed | 保持通过 | `vv/out:26 / 26` | INT vv 工具注册 |
| `vvccx_regen_l1` | Skipped | Skipped | 既有跳过 | `vv/out:32 / 32` | INFRA 外部 ccx |

### 单元和装配专跑

| 测试全名 | A 状态 | P1 状态 | 变化 | 日志定位 | 归属模块及依据 |
| --- | --- | --- | --- | --- | --- |
| `realcase_real_case_unit` | Passed | Passed | 保持通过 | `unit/out:3 / 3` | INT 装配夹具与驱动 |
| `realcase_real_case_assembly` | Failed | Passed | 转绿 | `asm1/out:69 / 68` | INT 装配夹具与驱动 |
| `realcase_real_case_assembly` | Failed | Passed | 转绿 | `asm2/out:69 / 68` | INT 装配夹具与驱动 |
| `realcase_real_case_assembly` | Failed | Passed | 转绿 | `asm3/out:69 / 68` | INT 装配夹具与驱动 |

### M3 专跑

| 测试全名 | A 状态 | P1 状态 | 变化 | 日志定位 | 归属模块及依据 |
| --- | --- | --- | --- | --- | --- |
| `fvm_fvm_case_e2e` | Passed | Passed | 保持通过 | `m3/out:9 / 9` | M3 / INT 求解链 |
| `solve_fvm_default_amg` | Passed | Passed | 保持通过 | `m3/out:7 / 7` | M3-LS 默认 AMG |
| `solve_fvm_elastic` | Passed | Passed | 保持通过 | `m3/out:5 / 5` | M3 FVM 求解 |
| `solve_fvm_thermal` | Passed | Passed | 保持通过 | `m3/out:3 / 3` | M3 FVM 求解 |

### 既有失败与基线首错

| 名称 | 原文和定位 | 归属、实测范围 |
|---|---|---|
| field_compare_fem_fvm | 两端 `tests/integration/field_compare/fixtures.py:244` 均要求 `assert any(b"3-2-1 constrained_dofs=6 (3+2+1)" in log for log in logs), logs`。首个异常为 `AssertionError`，载荷含 FVM_ENERGY、FVM_LINEAR 和 FVM_ELASTIC，缺所需事件。`A/logs/vv/out:61–63`、`P1/logs/vv/out:59–61` | INT 夹具 / M3 日志边界。该文案在 `apps/chipcae-solve/src/pipeline.cpp:932` 发出，当前 FVM 路径的日志没给这串文本。后续温升比较未到达，缺事件本身不能证明物理约束缺失。|
| realcase_real_case_assembly | A 的 `usage error: invalid or duplicate material id`，见 `A/logs/vv/out:122` 和 `A/logs/asm{1,2,3}/out:68`。 | INT。四份材料档中 copper 均出现两次，触发 `tools/vv/real_case_e2e.py:569–582` 的 _material_content 校验。尚未执行组合装配导入或求解，M1、M2、M3、M3-LS 无失败证据。 |

### 新红及退化清单

无。没有 Passed 变坏、原名消失或新增未 Passed。两端均未见 Timeout、xfail 或范围内缺注册。

### 跳过清单

| 测试全名 | A / P1 | 原因原文 | 位置与归属 |
|---|---|---|---|
| vvccx_regen_l1 | Skipped / Skipped | `SKIP: ccx executable unavailable: ccx` | `{A,P1}/logs/vv/Testing/LastTest.log:582–585`，INFRA 外部依赖。单元内模拟的版本和包缺失诊断不作为实机首因。 |
| field_compare_outline_bbox | Skipped / Skipped | `SKIP: BLOCKED-BY #205 (column_gmg rejects outline without cut cells)` | `{A,P1}/logs/vv/Testing/LastTest.log:1231`，M3 求解器适用条件。 |

### 未运行清单

两端过滤后应执行的注册和 M 单项中的 NotRun 均为无。下列两项是有意排除，另列下游未到达步骤。A 的 C10 仅检查失败 result 的分类。

| 测试全名或步骤 | 范围、原因和定位 | 归属 |
|---|---|---|
| realcase_real_case_thermal | 真实板 kind，本卡不运行，未验证，不算通过。A/P1 的 Nall 与 Nfilter 差集。 | INT 简报边界 |
| realcase_real_case_warpage | 真实板 kind，本卡不运行，未验证，不算通过。A/P1 的 Nall 与 Nfilter 差集。 | INT 简报边界 |
| A 标签与三次专跑的组合装配导入、预览、np1_r1、np1_r2、np2_r1、W4 及 inspect | 材料 ID 校验中止，四份 run_record 均为 commands=[]、digests={}。C1–C9、A1–A3、W1/W2/W4 未执行，未生成装配 stack、case/profile、manifest、事件或解。 | INT 首错。M1/M2/M3/M3-LS 后续阶段无数据。 |
| field_compare_fem_fvm 下游比较 | 两端既有事件断言中止，首错和位置见上表。 | INT / M3 |

## 独立 M 主线装配回归（实测）

仅列名 realcase_real_case_assembly 一项并连续专跑三次。无 vv、unit 或 M3 扩展。各次记录和检查值在下节的 M 小节单列。

| 轮 | CTest | 退出 | 记录退出 | verdict | 装配判定满足 | 定位 | 归属 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| asm1 | Failed | 8 | 1 | fail | False | M/logs/asm1/out:69 | M2 网格预览，M1 导入已完成 |
| asm2 | Failed | 8 | 1 | fail | False | M/logs/asm2/out:69 | M2 网格预览，M1 导入已完成 |
| asm3 | Failed | 8 | 1 | fail | False | M/logs/asm3/out:69 | M2 网格预览，M1 导入已完成 |

**M 红项**　三次原文均为 `HIERARCHY_INVALID: hierarchy padding violates budget or max_ratio`。见 `M/logs/asm{1,2,3}/out:68–69` 及各记录同级 `logs/preview.stderr.log:1`。三次 import 均退出 0，preview 均退出 4，记录退出 1，CTest 退出 8。M 无 Skipped 或 CTest NotRun。

**M 未到达**　每次只记录 import、preview 两条子命令。`tools/vv/real_case_e2e.py:1642–1648` 在预览失败后返回。主解、读回、W4、inspect 未执行。A2、求解后 cut 数、材料集合、热力迭代、实际 PC、残差和 KSP reason 均无数据。

**M 定位**　预览实参为 `--nx 4 --ny 4 --levels 0 --max-ratio 100`，未传 --cell-budget 或每层最少单元数选项。`mesh/background/include/chipcae/mesh/background/tensor_grid.hpp:15` 默认预算 50000。`mesh/background/src/tensor_grid.cpp:517–541,599–603` 在 prepare 失败或 within_budget 为假时共用该报错。按首错归 M2。仅凭日志不能区分具体分支或确定引入提交，未调参复试。

<a id="runs"></a>

## 装配逐轮原值、归档和独立复算（实测）

vv 行的退出码属于整个标签命令，记录退出码属于装配。asm1–3 是连续三次专跑。各轮恰有一份 assembly 记录，入口均为 synthetic、nps=[1,2]、repeat=2。warpage 就绪。归档核对源文件及副本哈希，清理后源临时目录均已消失。

### A 装配

| 轮 | CTest | 命令退出 | 记录退出 | verdict | needs_attention | notes | 文件数 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| vv | Failed | 8 | 2 | fail | `[]` | `["usage error: invalid or duplicate material id"]` | 17 |
| asm1 | Failed | 8 | 2 | fail | `[]` | `["usage error: invalid or duplicate material id"]` | 17 |
| asm2 | Failed | 8 | 2 | fail | `[]` | `["usage error: invalid or duplicate material id"]` | 17 |
| asm3 | Failed | 8 | 2 | fail | `[]` | `["usage error: invalid or duplicate material id"]` | 17 |

| 轮 | C1 | C2 | C3 | C4 | C5 | C6 | C7 | C8 | C9 | C10 | A1 | A2 | A3 | W1 | W2 | W4 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| vv | null | null | null | null | null | null | null | null | null | true | null | null | null | null | null | null |
| asm1 | null | null | null | null | null | null | null | null | null | true | null | null | null | null | null | null |
| asm2 | null | null | null | null | null | null | null | null | null | true | null | null | null | null | null | null |
| asm3 | null | null | null | null | null | null | null | null | null | true | null | null | null | null | null | null |

| 轮 | run_record.json（相对该端） | 记录 SHA-256 |
| --- | --- | --- |
| vv | `archive/vv/chipcae-realcase-e2e-ywzj6c63/outputs/20261217_3785413/assembly/run_record.json` | `11fccd935a697892d09971df6c684e843a045ee7a877e31c35d685ac87084aff` |
| asm1 | `archive/asm1/chipcae-realcase-e2e-quq0sc1d/outputs/20261217_3785413/assembly/run_record.json` | `11fccd935a697892d09971df6c684e843a045ee7a877e31c35d685ac87084aff` |
| asm2 | `archive/asm2/chipcae-realcase-e2e-cmlzuxxa/outputs/20261217_3785413/assembly/run_record.json` | `11fccd935a697892d09971df6c684e843a045ee7a877e31c35d685ac87084aff` |
| asm3 | `archive/asm3/chipcae-realcase-e2e-de1u5wyr/outputs/20261217_3785413/assembly/run_record.json` | `11fccd935a697892d09971df6c684e843a045ee7a877e31c35d685ac87084aff` |

四轮均为相同首错。记录的 readiness.reason 为 `not evaluated: input validation pending`。入口未传 linear，参数校验先失败，jacobi 只是读码默认值。只有板级 board.stack.json，不能代替装配 stack.json。C10=true 仅说明诊断 result 的分类有效。以下“未到达”均指材料重复，实际 PC、迭代、残差、KSP reason、digest 和并行差值无数据。

| 轮 | np1_r1 热/力 | np1_r2 热/力 | np2_r1 热/力 | W4 热/力 | C7 / C8 复核 |
| --- | --- | --- | --- | --- | --- |
| vv | 未到达 | 未到达 | 未到达 | 未到达 | 缺重复 / 缺 np2，均不通过 |
| asm1 | 未到达 | 未到达 | 未到达 | 未到达 | 缺重复 / 缺 np2，均不通过 |
| asm2 | 未到达 | 未到达 | 未到达 | 未到达 | 缺重复 / 缺 np2，均不通过 |
| asm3 | 未到达 | 未到达 | 未到达 | 未到达 | 缺重复 / 缺 np2，均不通过 |

### P1 装配

| 轮 | CTest | 命令退出 | 记录退出 | verdict | needs_attention | notes | 文件数 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| vv | Passed | 8 | 0 | pass | `[]` | `["示意材料参数（BT/TIM/胶），数值只证明链路，不作物理结论","T_cell optional field unavailable; cell extrema not measured","Rigid321: fixed-face diagnostic inapplicable; U_mean is diagnostic, threshold 待定"]` | 94 |
| asm1 | Passed | 0 | 0 | pass | `[]` | `["示意材料参数（BT/TIM/胶），数值只证明链路，不作物理结论","T_cell optional field unavailable; cell extrema not measured","Rigid321: fixed-face diagnostic inapplicable; U_mean is diagnostic, threshold 待定"]` | 94 |
| asm2 | Passed | 0 | 0 | pass | `[]` | `["示意材料参数（BT/TIM/胶），数值只证明链路，不作物理结论","T_cell optional field unavailable; cell extrema not measured","Rigid321: fixed-face diagnostic inapplicable; U_mean is diagnostic, threshold 待定"]` | 94 |
| asm3 | Passed | 0 | 0 | pass | `[]` | `["示意材料参数（BT/TIM/胶），数值只证明链路，不作物理结论","T_cell optional field unavailable; cell extrema not measured","Rigid321: fixed-face diagnostic inapplicable; U_mean is diagnostic, threshold 待定"]` | 94 |

| 轮 | C1 | C2 | C3 | C4 | C5 | C6 | C7 | C8 | C9 | C10 | A1 | A2 | A3 | W1 | W2 | W4 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| vv | true | true | true | true | true | true | true | true | true | true | true | true | true | true | true | true |
| asm1 | true | true | true | true | true | true | true | true | true | true | true | true | true | true | true | true |
| asm2 | true | true | true | true | true | true | true | true | true | true | true | true | true | true | true | true |
| asm3 | true | true | true | true | true | true | true | true | true | true | true | true | true | true | true | true |

| 轮 | run_record.json（相对该端） | 记录 SHA-256 |
| --- | --- | --- |
| vv | `archive/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/run_record.json` | `32c7bb2cf2ddc28f849f111ea619e37269c84b5b462e89487f53120204dfd24d` |
| asm1 | `archive/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/run_record.json` | `b305442ac0791e2dc6aefcc376bc2323f079ccdcd56f580f411325a20abade7a` |
| asm2 | `archive/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/run_record.json` | `8c5b8094953c65dbf760a2af47e97c8e0b4a073a0353db41469195809a5e493c` |
| asm3 | `archive/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/run_record.json` | `326d5e52f3276eb36787fb4bd9d046d8cd04b88b56205162906b1c7a268383fc` |

四轮的装配输出均无 SKIP 或 NEEDS-ATTENTION，16 项检查全为 true。标签轮的退出 8 来自 field_compare_fem_fvm。下表三个 digest 均由实存 manifest、VTKHDF 和事件复算，并与对应记录核对。C7 列为两次串行摘要比较。C8 列为两份串行逐一对并行的复核。

| 轮 | np1_r1 SHA-256 | np1_r2 SHA-256 | np2_r1 SHA-256 | C7 | C8 |
| --- | --- | --- | --- | --- | --- |
| vv | `067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb` | `067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb` | `d4bcb22c183e8f1f41b5deb1a7ae9a9131cb08d3e2b203cae1ac4e9b9fccbca7` | True | True |
| asm1 | `067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb` | `067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb` | `d4bcb22c183e8f1f41b5deb1a7ae9a9131cb08d3e2b203cae1ac4e9b9fccbca7` | True | True |
| asm2 | `067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb` | `067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb` | `d4bcb22c183e8f1f41b5deb1a7ae9a9131cb08d3e2b203cae1ac4e9b9fccbca7` | True | True |
| asm3 | `067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb` | `067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb` | `d4bcb22c183e8f1f41b5deb1a7ae9a9131cb08d3e2b203cae1ac4e9b9fccbca7` | True | True |

| 轮 | 对 np2_r1 | 量 | 串行 | 并行 | 绝对差 | 相对差 | 网格及分区 | ≤1e-8 且网格满足 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| vv | np1_r1 | T_max | 300.2984064902754 | 300.2984064902755 | 1.1368683772161603e-13 | 3.785795570823236e-16 | True | True |
| vv | np1_r1 | warpage_pv | 1.4790910363415581e-07 | 1.4790910363634034e-07 | 2.1845244407484423e-18 | 1.4769371100725017e-11 | True | True |
| vv | np1_r2 | T_max | 300.2984064902754 | 300.2984064902755 | 1.1368683772161603e-13 | 3.785795570823236e-16 | True | True |
| vv | np1_r2 | warpage_pv | 1.4790910363415581e-07 | 1.4790910363634034e-07 | 2.1845244407484423e-18 | 1.4769371100725017e-11 | True | True |
| asm1 | np1_r1 | T_max | 300.2984064902754 | 300.2984064902755 | 1.1368683772161603e-13 | 3.785795570823236e-16 | True | True |
| asm1 | np1_r1 | warpage_pv | 1.4790910363415581e-07 | 1.4790910363634034e-07 | 2.1845244407484423e-18 | 1.4769371100725017e-11 | True | True |
| asm1 | np1_r2 | T_max | 300.2984064902754 | 300.2984064902755 | 1.1368683772161603e-13 | 3.785795570823236e-16 | True | True |
| asm1 | np1_r2 | warpage_pv | 1.4790910363415581e-07 | 1.4790910363634034e-07 | 2.1845244407484423e-18 | 1.4769371100725017e-11 | True | True |
| asm2 | np1_r1 | T_max | 300.2984064902754 | 300.2984064902755 | 1.1368683772161603e-13 | 3.785795570823236e-16 | True | True |
| asm2 | np1_r1 | warpage_pv | 1.4790910363415581e-07 | 1.4790910363634034e-07 | 2.1845244407484423e-18 | 1.4769371100725017e-11 | True | True |
| asm2 | np1_r2 | T_max | 300.2984064902754 | 300.2984064902755 | 1.1368683772161603e-13 | 3.785795570823236e-16 | True | True |
| asm2 | np1_r2 | warpage_pv | 1.4790910363415581e-07 | 1.4790910363634034e-07 | 2.1845244407484423e-18 | 1.4769371100725017e-11 | True | True |
| asm3 | np1_r1 | T_max | 300.2984064902754 | 300.2984064902755 | 1.1368683772161603e-13 | 3.785795570823236e-16 | True | True |
| asm3 | np1_r1 | warpage_pv | 1.4790910363415581e-07 | 1.4790910363634034e-07 | 2.1845244407484423e-18 | 1.4769371100725017e-11 | True | True |
| asm3 | np1_r2 | T_max | 300.2984064902754 | 300.2984064902755 | 1.1368683772161603e-13 | 3.785795570823236e-16 | True | True |
| asm3 | np1_r2 | warpage_pv | 1.4790910363415581e-07 | 1.4790910363634034e-07 | 2.1845244407484423e-18 | 1.4769371100725017e-11 | True | True |

各次求解均列请求 PC 和 FVM_LINEAR 事件实际 PC。迭代和 final_residual 取对应字段末条 ResidualBatch，交叉核对 FVM_LINEAR，np1_r1 另核对记录 solver。KSP reason 未在成功事件或求解 stdout/stderr 中给出，不由 exit=0 推断编号。墙钟及峰值来自 run_record.commands，秒数显示至小数点后六位，np2 由 MPI 启动器执行。

| 轮 | 求解 | 退出 | 请求 PC | 热 PC | 热迭代 | 热 final_residual | 力 PC | 力迭代 | 力 final_residual | 热 / 力 KSP reason | imbalance | 墙钟 s | RSS KiB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| vv | np1_r1 | 0 | gamg | hypre | 15 | 7.177361605745808e-13 | gamg | 89 | 6.151935073135305e-12 | 未输出 / 未输出 | 9.37677755818327e-14 | 4.494881 | 232800 |
| vv | np1_r2 | 0 | gamg | hypre | 15 | 7.177361605745808e-13 | gamg | 89 | 6.151935073135305e-12 | 未输出 / 未输出 | 9.37677755818327e-14 | 4.566788 | 232864 |
| vv | np2_r1 | 0 | gamg | hypre | 16 | 4.0844024414772485e-13 | gamg | 90 | 6.412820922089788e-12 | 未输出 / 未输出 | 7.619732459102501e-14 | 3.849208 | 195064 |
| vv | W4 | 0 | gamg | hypre | 0 | 0.0 | gamg | 0 | 0.0 | 未输出 / 未输出 | 0 | 2.851169 | 220664 |
| asm1 | np1_r1 | 0 | gamg | hypre | 15 | 7.177361605745808e-13 | gamg | 89 | 6.151935073135305e-12 | 未输出 / 未输出 | 9.37677755818327e-14 | 4.309659 | 225496 |
| asm1 | np1_r2 | 0 | gamg | hypre | 15 | 7.177361605745808e-13 | gamg | 89 | 6.151935073135305e-12 | 未输出 / 未输出 | 9.37677755818327e-14 | 4.419926 | 225552 |
| asm1 | np2_r1 | 0 | gamg | hypre | 16 | 4.0844024414772485e-13 | gamg | 90 | 6.412820922089788e-12 | 未输出 / 未输出 | 7.619732459102501e-14 | 3.816412 | 194700 |
| asm1 | W4 | 0 | gamg | hypre | 0 | 0.0 | gamg | 0 | 0.0 | 未输出 / 未输出 | 0 | 2.819467 | 220416 |
| asm2 | np1_r1 | 0 | gamg | hypre | 15 | 7.177361605745808e-13 | gamg | 89 | 6.151935073135305e-12 | 未输出 / 未输出 | 9.37677755818327e-14 | 4.325285 | 225632 |
| asm2 | np1_r2 | 0 | gamg | hypre | 15 | 7.177361605745808e-13 | gamg | 89 | 6.151935073135305e-12 | 未输出 / 未输出 | 9.37677755818327e-14 | 4.558902 | 225528 |
| asm2 | np2_r1 | 0 | gamg | hypre | 16 | 4.0844024414772485e-13 | gamg | 90 | 6.412820922089788e-12 | 未输出 / 未输出 | 7.619732459102501e-14 | 3.855189 | 195184 |
| asm2 | W4 | 0 | gamg | hypre | 0 | 0.0 | gamg | 0 | 0.0 | 未输出 / 未输出 | 0 | 2.851884 | 220468 |
| asm3 | np1_r1 | 0 | gamg | hypre | 15 | 7.177361605745808e-13 | gamg | 89 | 6.151935073135305e-12 | 未输出 / 未输出 | 9.37677755818327e-14 | 4.591148 | 225524 |
| asm3 | np1_r2 | 0 | gamg | hypre | 15 | 7.177361605745808e-13 | gamg | 89 | 6.151935073135305e-12 | 未输出 / 未输出 | 9.37677755818327e-14 | 4.897267 | 225572 |
| asm3 | np2_r1 | 0 | gamg | hypre | 16 | 4.0844024414772485e-13 | gamg | 90 | 6.412820922089788e-12 | 未输出 / 未输出 | 7.619732459102501e-14 | 3.772278 | 194968 |
| asm3 | W4 | 0 | gamg | hypre | 0 | 0.0 | gamg | 0 | 0.0 | 未输出 / 未输出 | 0 | 2.827246 | 220468 |

以下为对应 solve 日志中的中间重启诊断。重启后该热求解退出 0，最终值见上一表。

| 轮 | 求解 | 原文 |
| --- | --- | --- |
| vv | np2_r1 | `FVM_LINEAR_RESTART field=T k=1 true_residual=1.099550786807471e-12` |
| asm1 | np2_r1 | `FVM_LINEAR_RESTART field=T k=1 true_residual=1.099550786807471e-12` |
| asm2 | np2_r1 | `FVM_LINEAR_RESTART field=T k=1 true_residual=1.099550786807471e-12` |
| asm3 | np2_r1 | `FVM_LINEAR_RESTART field=T k=1 true_residual=1.099550786807471e-12` |

W4 均检查两面固定温度载荷。U 列为非零数 / 分量总数，T 列为与 T_ref 不完全相等的点数 / 点总数。空 cut 块不代替非空 hex 检查。

| 轮 | 两面固定 T_ref | T_ref | T_max | warpage_pv | U_mag_max | hex U | cut U | hex T | cut T |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| vv | True | 298.15 | 298.15 | 0 | 0 | 0/42927 | 0/0 | 0/14309 | 0/0 |
| asm1 | True | 298.15 | 298.15 | 0 | 0 | 0/42927 | 0/0 | 0/14309 | 0/0 |
| asm2 | True | 298.15 | 298.15 | 0 | 0 | 0/42927 | 0/0 | 0/14309 | 0/0 |
| asm3 | True | 298.15 | 298.15 | 0 | 0 | 0/42927 | 0/0 | 0/14309 | 0/0 |

| 轮 | 内部求解 | 启动 UTC+8 | 可用 KiB | load1 | 门前暂缓次数 |
| --- | --- | --- | --- | --- | --- |
| vv | solve_np1_r1 | 12-17T17:25:47 | 8175780 | 5.93 | 32 |
| vv | solve_np1_r2 | 12-17T17:25:52 | 8396068 | 5.62 | 0 |
| vv | solve_np2_r1 | 12-17T17:25:57 | 8306036 | 5.81 | 0 |
| vv | solve_W4 | 12-17T17:26:01 | 7971064 | 5.5 | 0 |
| asm1 | solve_np1_r1 | 12-17T17:26:50 | 8647896 | 4.75 | 0 |
| asm1 | solve_np1_r2 | 12-17T17:26:54 | 8540264 | 5.17 | 0 |
| asm1 | solve_np2_r1 | 12-17T17:26:59 | 8576056 | 4.92 | 0 |
| asm1 | solve_W4 | 12-17T17:27:03 | 8456828 | 4.92 | 0 |
| asm2 | solve_np1_r1 | 12-17T17:27:08 | 8478868 | 5.16 | 0 |
| asm2 | solve_np1_r2 | 12-17T17:27:13 | 8528772 | 4.99 | 0 |
| asm2 | solve_np2_r1 | 12-17T17:27:18 | 8558492 | 4.83 | 0 |
| asm2 | solve_W4 | 12-17T17:27:22 | 8743360 | 4.6 | 0 |
| asm3 | solve_np1_r1 | 12-17T17:27:27 | 8794988 | 4.95 | 0 |
| asm3 | solve_np1_r2 | 12-17T17:27:32 | 8845932 | 4.72 | 0 |
| asm3 | solve_np2_r1 | 12-17T17:27:37 | 8917664 | 4.58 | 0 |
| asm3 | solve_W4 | 12-17T17:27:41 | 8696016 | 4.21 | 0 |

### M 独立主线

| 轮 | CTest | 命令退出 | 记录退出 | verdict | needs_attention | notes | 文件数 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| asm1 | Failed | 8 | 1 | fail | `[]` | `["示意材料参数（BT/TIM/胶），数值只证明链路，不作物理结论","preview exit 4: HIERARCHY_INVALID: hierarchy padding violates budget or max_ratio","preview rejected input; its independent grid uses the default cell budget"]` | 37 |
| asm2 | Failed | 8 | 1 | fail | `[]` | `["示意材料参数（BT/TIM/胶），数值只证明链路，不作物理结论","preview exit 4: HIERARCHY_INVALID: hierarchy padding violates budget or max_ratio","preview rejected input; its independent grid uses the default cell budget"]` | 37 |
| asm3 | Failed | 8 | 1 | fail | `[]` | `["示意材料参数（BT/TIM/胶），数值只证明链路，不作物理结论","preview exit 4: HIERARCHY_INVALID: hierarchy padding violates budget or max_ratio","preview rejected input; its independent grid uses the default cell budget"]` | 37 |

| 轮 | C1 | C2 | C3 | C4 | C5 | C6 | C7 | C8 | C9 | C10 | A1 | A2 | A3 | W1 | W2 | W4 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| asm1 | false | null | null | null | null | null | null | null | false | true | true | null | false | null | null | null |
| asm2 | false | null | null | null | null | null | null | null | false | true | true | null | false | null | null | null |
| asm3 | false | null | null | null | null | null | null | null | false | true | true | null | false | null | null | null |

| 轮 | run_record.json（相对该端） | 记录 SHA-256 |
| --- | --- | --- |
| asm1 | `archive/asm1/chipcae-realcase-e2e-yfdoxqf4/outputs/20261217_e940205/assembly/run_record.json` | `50e72db945cd176fbb2b9438024fee66b9f177c9ba41185c7e07ca879c410b84` |
| asm2 | `archive/asm2/chipcae-realcase-e2e-gtzh50vc/outputs/20261217_e940205/assembly/run_record.json` | `1cc9d8380d59ab5778f1c85ea2cd8d8ab625c08ff9204ab1fa54a298e573eb22` |
| asm3 | `archive/asm3/chipcae-realcase-e2e-pf_zeepx/outputs/20261217_e940205/assembly/run_record.json` | `7b81342c2c32af1a120e67f28e72e7dcf4c9807ed0f212b71edc47b2fc00a301` |

三轮的请求均为 gamg、rtol=1e-12，未设 max_iter。case 和两个 CPU profile 已生成，未启动求解。下列各列均受同一预览首错阻断，digests={}，C7 和 C8 均不通过。

| 轮 | np1_r1 热/力 | np1_r2 热/力 | np2_r1 热/力 | W4 热/力 | C7 / C8 复核 |
| --- | --- | --- | --- | --- | --- |
| asm1 | 未到达 | 未到达 | 未到达 | 未到达 | 缺重复 / 缺 np2 |
| asm2 | 未到达 | 未到达 | 未到达 | 未到达 | 缺重复 / 缺 np2 |
| asm3 | 未到达 | 未到达 | 未到达 | 未到达 | 缺重复 / 缺 np2 |

| 轮 | 导入退出 | 预览退出 | 预览墙钟 s | 预览 RSS KiB | 装配 stack.json SHA-256 | 焊接数 | 两部件均 box 无 polygon |
| --- | --- | --- | --- | --- | --- | --- | --- |
| asm1 | 0 | 4 | 1.499664 | 51660 | `d26f8202eca143aba2421dc2b0a061dafda5541c702e1b986f1de145a4d8e93f` | 1 | True |
| asm2 | 0 | 4 | 1.500202 | 51600 | `d26f8202eca143aba2421dc2b0a061dafda5541c702e1b986f1de145a4d8e93f` | 1 | True |
| asm3 | 0 | 4 | 1.495236 | 51660 | `d26f8202eca143aba2421dc2b0a061dafda5541c702e1b986f1de145a4d8e93f` | 1 | True |

M 的三份已导入 stack 均有 5 层，依次为 F.Cu、Core、B.Cu、assembly#3、assembly#4，n_elem_min 为 [1,23,1,1,1]。后两层共 2 个 lid 和 4 个 stiffener 的 copper 区域，均有 box 且无 polygon。M1 已给出焊接整数 1。按原读法静态可得 expected={copper}，没有 VTKHDF 解来验证 present，不能据此判 A2 或 inspect 通过。

### P1 预条件子与残差的解释（读码对照实测）

每份实际 case 均为 gamg、rtol=1e-12，未显式给 max_iter。CPU profile 分别为 ranks=1、2，gpus=0。请求与实际 PC 由不同字段提供。`apps/chipcae-solve/src/fvm_thermal_pc.hpp:11–14` 在有 HYPRE 时把热端 gamg 映射到 hypre，FVM 的有效能力可见默认 AMG 注册的 --have-hypre 1。力学 FVM_LINEAR 报 gamg。标签轮中 P1 的首次主解在 17:20:27–17:25:37 共记录 32 次负载超 6，17:25:47 负载回到 5.93 后启动，整轮墙钟包含该等待，不能当成数值求解耗时。

力学 final_residual 是物理残差绝对范数。`solvers/fvm/elastic/src/elastic.cpp:1806–1862` 要求 reason 为正且范数有限，限值取 1e-30、rtol × RHS 范数、8ε × 矩阵范数 × 解范数的最大值。仅将该绝对值和 1e-12 直接相比不能判定不收敛。未改守卫，也未加诊断选项获取 KSP reason。

### 材料、区域、网格和容差

各端逐轮核对夹具原材料内容及顺序，包含 elastic 与 thermal_expansion 的首温度和每列首值。下表按端合并完全相同的输入值。A 含额外的第二份 copper。板级 stack 与组合装配 stack 分列。

| 端 | 轮数 | 完整 ID 顺序 | 原项保持 | 仅补缺项 | 材料 SHA-256 | board.stack.json SHA-256 |
| --- | --- | --- | --- | --- | --- | --- |
| A | 4 | `organic_eq, sac305_ball_eq, underfill, silicon, copper, fr4_eq, copper` | True | False | `bfa358f395e335af7ee0a0fb36baf5577033c697c74bb4a50d197d179bc640e8` | `794316ea857ec5077a07789a1cc5c27846389865af8296f9c439d79dd8236c03` |
| P1 | 4 | `organic_eq, sac305_ball_eq, underfill, silicon, copper, fr4_eq` | True | True | `8b512f1ee563e6098887949be7f63d12bef9f9a4a562f50db23d932a3e702d38` | `794316ea857ec5077a07789a1cc5c27846389865af8296f9c439d79dd8236c03` |

M 独立夹具记录

| 端 | 轮数 | 完整 ID 顺序 | 原项保持 | 仅补缺项 | 材料 SHA-256 | board.stack.json SHA-256 |
| --- | --- | --- | --- | --- | --- | --- |
| M | 3 | `organic_eq, sac305_ball_eq, underfill, silicon, copper, fr4_eq` | True | True | `8b512f1ee563e6098887949be7f63d12bef9f9a4a562f50db23d932a3e702d38` | `b0f78a85f39a2a272b49c9c98c100217bd0072770f1e05f7cf7006c1a86eb556` |

P1 四次的 n_elem_min 均为 [1,1,1,1,1]。P1 各次读回的 5 层为 F.Cu、Core、B.Cu、assembly#3 和 assembly#4。前三层 material=fr4_eq，body 分别为 F.Cu、Core、B.Cu，不满足 `body == "board"`。后两层缺省 body 为 board，均无层级 material。assembly#3 有 1 个 lid、4 个 stiffener 区域，assembly#4 有 1 个 lid 区域。6 个区域均为 copper、footprint.box，无 polygon。请求的两个部件也都为 copper，故原 A2 的 expected 恰为 `{copper}`。未将 inspect 的额外材料要求写回 A2。

P1 各次主解的 hex 名表为 `["fr4_eq","","copper"]`，实际使用的一基 ID 为 1、3，均合法。present 为 `{copper,fr4_eq}`，同时满足原 A2 和 inspect。焊接数取自 import_report 对应的记录字段。主解表内顺序为 np1_r1、np1_r2、np2_r1。W4 是单独均温解，不参与串并行对比。

| 轮 | 装配 stack.json SHA-256 | 焊接数 | 两部件均 box 无 polygon | 三份相同 mesh_sha256 | 三份分区 | 各次 hex+cut | A2 包含 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| P1/vv | `5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7` | 1 | True | `bbb394ee58b82e93fbb1307e2cc370f21f9ef4f2407a1280a06bac59f0f453f2` | `[1] / [1] / [2]` | `10432+0 / 10432+0 / 10432+0` | True |
| P1/asm1 | `5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7` | 1 | True | `bbb394ee58b82e93fbb1307e2cc370f21f9ef4f2407a1280a06bac59f0f453f2` | `[1] / [1] / [2]` | `10432+0 / 10432+0 / 10432+0` | True |
| P1/asm2 | `5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7` | 1 | True | `bbb394ee58b82e93fbb1307e2cc370f21f9ef4f2407a1280a06bac59f0f453f2` | `[1] / [1] / [2]` | `10432+0 / 10432+0 / 10432+0` | True |
| P1/asm3 | `5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7` | 1 | True | `bbb394ee58b82e93fbb1307e2cc370f21f9ef4f2407a1280a06bac59f0f453f2` | `[1] / [1] / [2]` | `10432+0 / 10432+0 / 10432+0` | True |

各轮 result.json 对照 parallel_rtol=1e-8、energy_imbalance=1e-9、synthetic_noncut_warpage_rtol=0.05，值均一致。入口网格与材料映射未改。未额外运行真实板、W3 或 W5。

### 装配内部命令与归档定位

这些命令由原驱动在同一次 CTest 内产生。每条命令的执行状态、耗时及 RSS 取自对应 run_record.commands，完整参数由同目录 cmd.txt 和记录双存。未单独调用这些命令。A 四轮均未生成内部命令。下表中每个阶段的退出码按实际顺序列出。

M 只到 import → preview。P1 的阶段顺序为 `import → preview → solve_np1_r1 → readback_np1_r1 → solve_np1_r2 → readback_np1_r2 → solve_np2_r1 → readback_np2_r1 → solve_W4 → readback_W4`。

| 端/轮 | 对应 cmd.txt SHA-256 | 各阶段退出码 |
| --- | --- | --- |
| P1/vv | `0b18edad9b73768a5fb5f870b5dfde11426967db4537c0da2ab3eefa30b3966d` | 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 |
| P1/asm1 | `afb6e7b4c9e2b5a8788999a1f8c5e38b251f5a3448ac59fc022b8b38fa6f9a82` | 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 |
| P1/asm2 | `bc23840082eab36196342e8aece65986fd609bb04c81dc14b81eda5b945a88f0` | 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 |
| P1/asm3 | `57364215513b6b4e6da8454883dd1d140c28581d16b6a0f887554c08f4b6e070` | 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 |
| M/asm1 | `838a665d24010495a529410d507fb257e5ba64bfbbf16dd35d759aba49413c47` | 0, 4 |
| M/asm2 | `16b39c60cb956b9ff6e1960d10c4af33bc44dc4787974590690f69c6e5df6bfa` | 0, 4 |
| M/asm3 | `545166a4df0bf3feb43a48dbcfa477483c88397c356a2549fbe535d0d0c88324` | 0, 4 |

<details><summary>展开原驱动内的 46 条子命令及退出码</summary>

```text
# P1/vv
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/kernel/chipcae-import --assembly /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/inputs/assembly.json -o /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/inputs/stack.json --report /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/inputs/defects.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/preview/chipcae-preview /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/inputs/stack.json -o /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/preview --nx 4 --ny 4 --levels 0 --max-ratio 100
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/np1_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/np1_r1 -o /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/np1_r1/readback.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/np1_r2
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/np1_r2 -o /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/np1_r2/readback.json
rc=0
$ /workspace/tools/env/bin/mpirun -n 2 /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/inputs/profile_r2.json --out /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/np2_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/np2_r1 -o /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/np2_r1/readback.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/auxiliary/W4/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/auxiliary/W4/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1 -o /var/tmp/hrv.Q6SpjQ/P1/vv/chipcae-realcase-e2e-vlx9389v/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1/readback.json
rc=0
# P1/asm1
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/kernel/chipcae-import --assembly /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/inputs/assembly.json -o /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/inputs/stack.json --report /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/inputs/defects.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/preview/chipcae-preview /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/inputs/stack.json -o /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/preview --nx 4 --ny 4 --levels 0 --max-ratio 100
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/np1_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/np1_r1 -o /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/np1_r1/readback.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/np1_r2
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/np1_r2 -o /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/np1_r2/readback.json
rc=0
$ /workspace/tools/env/bin/mpirun -n 2 /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/inputs/profile_r2.json --out /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/np2_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/np2_r1 -o /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/np2_r1/readback.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/auxiliary/W4/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/auxiliary/W4/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1 -o /var/tmp/hrv.Q6SpjQ/P1/asm1/chipcae-realcase-e2e-r6urd_yr/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1/readback.json
rc=0
# P1/asm2
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/kernel/chipcae-import --assembly /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/inputs/assembly.json -o /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/inputs/stack.json --report /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/inputs/defects.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/preview/chipcae-preview /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/inputs/stack.json -o /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/preview --nx 4 --ny 4 --levels 0 --max-ratio 100
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/np1_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/np1_r1 -o /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/np1_r1/readback.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/np1_r2
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/np1_r2 -o /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/np1_r2/readback.json
rc=0
$ /workspace/tools/env/bin/mpirun -n 2 /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/inputs/profile_r2.json --out /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/np2_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/np2_r1 -o /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/np2_r1/readback.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/auxiliary/W4/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/auxiliary/W4/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1 -o /var/tmp/hrv.Q6SpjQ/P1/asm2/chipcae-realcase-e2e-07odruef/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1/readback.json
rc=0
# P1/asm3
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/kernel/chipcae-import --assembly /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/inputs/assembly.json -o /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/inputs/stack.json --report /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/inputs/defects.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/preview/chipcae-preview /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/inputs/stack.json -o /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/preview --nx 4 --ny 4 --levels 0 --max-ratio 100
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/np1_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/np1_r1 -o /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/np1_r1/readback.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/np1_r2
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/np1_r2 -o /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/np1_r2/readback.json
rc=0
$ /workspace/tools/env/bin/mpirun -n 2 /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/inputs/profile_r2.json --out /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/np2_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/np2_r1 -o /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/np2_r1/readback.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/P1/b/apps/chipcae-solve/chipcae-solve --case /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/auxiliary/W4/inputs/case.json --profile /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/auxiliary/W4/inputs/profile_r1.json --out /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1
rc=0
$ /workspace/tools/env/bin/python3.12 /workspace/tmp/hrv.Q6SpjQ/P1/src/tools/vv/result_summary.py /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1 -o /var/tmp/hrv.Q6SpjQ/P1/asm3/chipcae-realcase-e2e-xcdszo5n/outputs/20261217_4e04829/assembly/auxiliary/W4/np1_r1/readback.json
rc=0
# M/asm1
$ /workspace/tmp/hrv.Q6SpjQ/M/b/kernel/chipcae-import --assembly /var/tmp/hrv.Q6SpjQ/M/asm1/chipcae-realcase-e2e-yfdoxqf4/outputs/20261217_e940205/assembly/inputs/assembly.json -o /var/tmp/hrv.Q6SpjQ/M/asm1/chipcae-realcase-e2e-yfdoxqf4/outputs/20261217_e940205/assembly/inputs/stack.json --report /var/tmp/hrv.Q6SpjQ/M/asm1/chipcae-realcase-e2e-yfdoxqf4/outputs/20261217_e940205/assembly/inputs/defects.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/M/b/preview/chipcae-preview /var/tmp/hrv.Q6SpjQ/M/asm1/chipcae-realcase-e2e-yfdoxqf4/outputs/20261217_e940205/assembly/inputs/stack.json -o /var/tmp/hrv.Q6SpjQ/M/asm1/chipcae-realcase-e2e-yfdoxqf4/outputs/20261217_e940205/assembly/preview --nx 4 --ny 4 --levels 0 --max-ratio 100
rc=4
# M/asm2
$ /workspace/tmp/hrv.Q6SpjQ/M/b/kernel/chipcae-import --assembly /var/tmp/hrv.Q6SpjQ/M/asm2/chipcae-realcase-e2e-gtzh50vc/outputs/20261217_e940205/assembly/inputs/assembly.json -o /var/tmp/hrv.Q6SpjQ/M/asm2/chipcae-realcase-e2e-gtzh50vc/outputs/20261217_e940205/assembly/inputs/stack.json --report /var/tmp/hrv.Q6SpjQ/M/asm2/chipcae-realcase-e2e-gtzh50vc/outputs/20261217_e940205/assembly/inputs/defects.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/M/b/preview/chipcae-preview /var/tmp/hrv.Q6SpjQ/M/asm2/chipcae-realcase-e2e-gtzh50vc/outputs/20261217_e940205/assembly/inputs/stack.json -o /var/tmp/hrv.Q6SpjQ/M/asm2/chipcae-realcase-e2e-gtzh50vc/outputs/20261217_e940205/assembly/preview --nx 4 --ny 4 --levels 0 --max-ratio 100
rc=4
# M/asm3
$ /workspace/tmp/hrv.Q6SpjQ/M/b/kernel/chipcae-import --assembly /var/tmp/hrv.Q6SpjQ/M/asm3/chipcae-realcase-e2e-pf_zeepx/outputs/20261217_e940205/assembly/inputs/assembly.json -o /var/tmp/hrv.Q6SpjQ/M/asm3/chipcae-realcase-e2e-pf_zeepx/outputs/20261217_e940205/assembly/inputs/stack.json --report /var/tmp/hrv.Q6SpjQ/M/asm3/chipcae-realcase-e2e-pf_zeepx/outputs/20261217_e940205/assembly/inputs/defects.json
rc=0
$ /workspace/tmp/hrv.Q6SpjQ/M/b/preview/chipcae-preview /var/tmp/hrv.Q6SpjQ/M/asm3/chipcae-realcase-e2e-pf_zeepx/outputs/20261217_e940205/assembly/inputs/stack.json -o /var/tmp/hrv.Q6SpjQ/M/asm3/chipcae-realcase-e2e-pf_zeepx/outputs/20261217_e940205/assembly/preview --nx 4 --ny 4 --levels 0 --max-ratio 100
rc=4
```

</details>

<a id="identity"></a>

## 身份、历史边界和提交差（实测）

本次从报告分支 `d7a645566be5f1ec1113a960085569046d5f0e6d` 续做。2026-12-17 16:59:49 +08:00 刷新 origin/main，FETCH_HEAD 与 M 相等。固定后不随远端漂移。17:37:22 +08:00 再读本地 origin/main 已为 `df73ebab91de2c2fe6166da37c048d3aa34a89c3`。该后续提交未测，M 保持开工值。下列 Git 命令全部退出 0，空的祖先检查输出表示关系成立。

| 角色 | 完整提交 | 用途 |
| --- | --- | --- |
| P2 #477 | `4c9b1aa3bed903e05b5f654538fa32188033c2b5` | A 已含 footprint.box |
| A | `3785413d42c53e312fdd984d6f38952a2bf049f2` | 唯一基线 |
| P1 #483 | `4e048294db17e0de48293ada7cc6fb550c805ff6` | 唯一对照 |
| H | `0b975188babe4a21d5004570358cca0da7b7f010` | #497 历史定位 |
| M | `e940205240ba7640cb767ebcdf2f49bc308d039f` | 本次独立主线 |

```text
$ git fetch origin main
rc=0
$ git rev-parse origin/main
e940205240ba7640cb767ebcdf2f49bc308d039f
rc=0
$ git rev-parse 3785413d '4e048294^1' 4e048294 0b975188 4c9b1aa3 origin/main
3785413d42c53e312fdd984d6f38952a2bf049f2
3785413d42c53e312fdd984d6f38952a2bf049f2
4e048294db17e0de48293ada7cc6fb550c805ff6
0b975188babe4a21d5004570358cca0da7b7f010
4c9b1aa3bed903e05b5f654538fa32188033c2b5
e940205240ba7640cb767ebcdf2f49bc308d039f
rc=0
$ git rev-list --parents -1 4e048294db17e0de48293ada7cc6fb550c805ff6
4e048294db17e0de48293ada7cc6fb550c805ff6 3785413d42c53e312fdd984d6f38952a2bf049f2
rc=0
$ git merge-base --is-ancestor 4c9b1aa3bed903e05b5f654538fa32188033c2b5 3785413d42c53e312fdd984d6f38952a2bf049f2
rc=0
$ git merge-base --is-ancestor 3785413d42c53e312fdd984d6f38952a2bf049f2 4e048294db17e0de48293ada7cc6fb550c805ff6
rc=0
$ git merge-base --is-ancestor 4e048294db17e0de48293ada7cc6fb550c805ff6 0b975188babe4a21d5004570358cca0da7b7f010
rc=0
$ git merge-base --is-ancestor 0b975188babe4a21d5004570358cca0da7b7f010 e940205240ba7640cb767ebcdf2f49bc308d039f
rc=0
$ git merge-base --is-ancestor 4e048294db17e0de48293ada7cc6fb550c805ff6 e940205240ba7640cb767ebcdf2f49bc308d039f
rc=0
$ git rev-list --count 3785413d42c53e312fdd984d6f38952a2bf049f2..0b975188babe4a21d5004570358cca0da7b7f010
11
rc=0
$ git rev-list --count 4e048294db17e0de48293ada7cc6fb550c805ff6..0b975188babe4a21d5004570358cca0da7b7f010
10
rc=0
$ git rev-list --count 3785413d42c53e312fdd984d6f38952a2bf049f2..4e048294db17e0de48293ada7cc6fb550c805ff6
1
rc=0
$ git rev-list --count 4e048294db17e0de48293ada7cc6fb550c805ff6..e940205240ba7640cb767ebcdf2f49bc308d039f
37
rc=0
$ git log --format='%H %P %s' 3785413d42c53e312fdd984d6f38952a2bf049f2..4e048294db17e0de48293ada7cc6fb550c805ff6
4e048294db17e0de48293ada7cc6fb550c805ff6 3785413d42c53e312fdd984d6f38952a2bf049f2 vv: v-int-real-case-assembly-e2e-unblock：合成装配 E2E 的三处测试侧阻塞一次修完（重复 copper、仅 (v-int-real-case-assembly-e2e-unblock) (#483)
rc=0
$ git diff --stat 3785413d42c53e312fdd984d6f38952a2bf049f2 4e048294db17e0de48293ada7cc6fb550c805ff6
 .../real_case_e2e/test_real_case_assembly.py       |   3 +
 .../real_case_e2e/test_real_case_unit.py           | 137 +++++++++++++++++++++
 tools/vv/real_case_e2e.py                          |   5 +-
 3 files changed, 144 insertions(+), 1 deletion(-)
rc=0
```

P1 只有 A 这一个父提交。旧简报第 6 条的三点式 diff 与两端直比逐字节一致。三点式 stat 与上方相同，门相关原文如下。

```text
$ git diff 3785413d42c53e312fdd984d6f38952a2bf049f2...4e048294db17e0de48293ada7cc6fb550c805ff6 --stat
 .../real_case_e2e/test_real_case_assembly.py       |   3 +
 .../real_case_e2e/test_real_case_unit.py           | 137 +++++++++++++++++++++
 tools/vv/real_case_e2e.py                          |   5 +-
 3 files changed, 144 insertions(+), 1 deletion(-)
rc=0
$ git diff 3785413d42c53e312fdd984d6f38952a2bf049f2...4e048294db17e0de48293ada7cc6fb550c805ff6 | grep -E '^[-+].*(rtol|max_iter|PARALLEL_RTOL|energy_imbalance|synthetic_noncut_warpage_rtol|TIMEOUT|SKIP|xfail)'
+            "linear": {"preconditioner": "gamg", "rtol": 1e-12},
+        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
+        self.assertNotIn("max_iter", params["linear"])
+        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
rc=0
```

第 1 行在夹具中显式选择 gamg，rtol 仍为 1e-12。第 2 行断言 linear 字典精确相等。第 3 行明确拒绝 max_iter 键，这处文本命中没有设置迭代上限。第 4 行在参数校验后再次确认字典。未命中其它门。完整补丁归档为 `diff`，SHA-256 为 `375465f5f347b1a9c57f1cb5e6dbec2755f6f997d9d061bda51884a6eb161dbf`。

## 对照边界与原断言（读码）

A 与 P1 只相差整个 #483。三个改动一起进入对照，无法把一次整体结果拆成三项各自的效果。P2 已在 A 内。H 是 #497 的历史取证点。P1 之后至 H 还有 10 个提交，至 M 还有 37 个。H 与 M 均不参与 A/P1 计分。

| 文件及位置（P1） | 对照结果 |
|---|---|
| `tests/integration/real_case_e2e/test_real_case_assembly.py:20–32` | 两端先截取各材料 elastic 和 thermal_expansion 表中首个温度及每列首值，设 constant/clamp，保留其余内容与原顺序。A 无条件深拷贝首材料，依次追加 fr4_eq 和 copper。P1 仅在相同大小写的 ID 缺失时追加。Copper 与 copper 不合并，既有项不替换。 |
| 同文件 `assembly_params` 返回处 | A 省略 linear，驱动默认 jacobi、1e-12。P1 显式 gamg、1e-12。均未指定 max_iter。输入仍是 4×4、levels=0、max_ratio=100、min_elems_per_layer=1。 |
| `test_real_case_unit.py` 增加的辅助函数与两组用例 | 首温度期望从输入独立构造。6 项核对只补 fr4_eq、原铜内容、两种已有材料的顺序和全部内容、大小写、精确 linear 键及不覆盖迭代上限、[1,2] 和 repeat=2 的参数校验。4 项核对仅有 regions 时默认 board、显式 board 去重、层级 material 优先、排除非 board 层且纳入请求部件。CAD 替身仅在原单测内。 |
| `tools/vv/real_case_e2e.py:1049–1059` | 原先直接取 board 层的 material。P1 有该键时照旧，否则读取该层各 region 的 material。默认 body=board，排除非 board 层，预先纳入请求部件的材料，按集合去重。A2 的期望包含关系不变。 |

### 调用、注册与归属

- INT 的唯一装配入口是 `run_synthetic("assembly", source_root(), assembly_params, inspect_assembly)`。共用 `test_real_case_thermal.py:53` 起的函数，先判 readiness，再在原 TemporaryDirectory 中调用 `run_item(kind, params, out_root, nps, repeat, source_root)`。发现 MPI 时取 [1,2]、repeat=2，串行两次、并行一次。失败沿用原退出，成功核对记录、result 分类与 inspect。就绪探测 warpage 不会执行该 kind。
- `real_case_e2e/CMakeLists.txt:1–16` 和 `cmake/ChipcaeAutoTests.cmake:81–83` 注册 integration、numerical、vv，unit 去掉 numerical。TIMEOUT=1800，Python 退出 77 记 Skipped。ECAD、HDF5 和三个目标控制 CHIPCAE_IMPORT_EXE、CHIPCAE_PREVIEW_EXE、CHIPCAE_SOLVE_EXE，sp4_step_fixtures 提供 SP4_FIXTURE_GENERATOR。对应导入、预览网格、求解和夹具分别归 M1、M2、M3、INT。
- `tests/solve/CMakeLists.txt:363–374` 在 MFEM、MPI、HDF5 后端和 chipcae_fvm 目标存在时注册默认 AMG，归 M3-LS。`solvers/fvm/{,elastic/}CMakeLists.txt` 的热和力学注册要求 BUILD_TESTS、MFEM 和 MFEM_USE_PETSC，归 M3。`tests/integration/fvm_case_e2e/CMakeLists.txt:1,185–204` 自动注册，输入目标提供 loader probe，ECAD、MFEM、MPI、HDF5 和三个 CLI 目标提供执行环境。该项按简报计入 M3 回归，驱动归 INT。只运行既有注册。

### 判断规则

1. 三次专跑逐次要求退出 0、CTest Passed、无 SKIP 或 NEEDS-ATTENTION、记录退出 0、verdict=pass、needs_attention=[]，C1–C10、A1–A3 与就绪时 W1/W2/W4 均须为布尔 True。缺输出、null、跳过和 xfail 不计通过。标签轮独立保留。
2. C7 校验两份完整串行 digest 逐位相等。用对应版本的 `decode_events`、`run_digest` 与 `digest_sha256` 从归档复算，涵盖网格、摘要、字段字节、迭代和残差。C8 要求每份串行与 np2 的 mesh_sha256 相同，分区分别为 [1]、[2]。T_max 与适用的 warpage_pv 均须有限，按 PARALLEL_RTOL=1e-8，非零分母取 `abs(parallel-serial)/abs(serial) <= 1e-8`，双零通过，串行单独为零则未定义、不通过。无 np2 不通过。
3. A1 核对导入、部件、焊接数及缺陷等级。inspect 要求 lid、stiffener 均存在，各自有 footprint.box，无 polygon，hex 材料含 copper、fr4_eq，cut 单元总数为 0，welded_interfaces 为整数。A2 从 hex 和 cut 的 material_id 按各自材料名表作合法一基索引检查，保持 `set(expected) <= present`。A3 核对检查项集合、失败和缺失。W4 用两面固定 T_ref 的实际辅助解，warpage_pv、U_mag_max 及 hex/cut 位移分量均须为零。
4. `solvers/fvm/src/thermal.cpp:384–445,503–530,568–598` 对非零右端要求正的 KSP reason、有限的 Dot2 相对残差且其范数不超过 configured_rtol × RHS 范数，校正步保留同一守卫。记录报告的常规双精度残差为 rho_double，失败诊断取 true_residual。不能用常规残差替换 Dot2 判断。零右端有独立分支。C4 约束 `abs(imbalance) <= 1e-9`，结果容差保留 energy_imbalance=1e-9 和 synthetic_noncut_warpage_rtol=0.05。后者不构成装配的 W5 实测。
5. M 保留相同装配夹具。其驱动已支持额外的 mechanics 选项，原入口仍默认 fvm.solid。M 的 `_check_w4` 温度回读允许 4 ULP，A/P1 要求精确 T_ref，三端的零翘曲和零位移要求一致。M 的 thermal.cpp 另有 TSIRM 内层选项处理，未做任何选项注入。

<a id="environment"></a>

## 隔离、工具链和日志索引（实测）

三端均在同一 Linux CPU box 取证。每端创建独立的 detached worktree、空 b 目录、logs 和 archive。报告工作树仅写本文。各自的 `before`、`built`、`pretest`、`after` 四对 .head 和 .status 存放原始 HEAD 与 porcelain。每次还核实当前分支名为空。以下命令各退出 0，四次 Git 检查具有相同输出。

| 端 | 四次 HEAD | 四次 porcelain | 状态 |
| --- | --- | --- | --- |
| A | `3785413d42c53e312fdd984d6f38952a2bf049f2` | 空 / 空 / 空 / 空 | 分离头 |
| P1 | `4e048294db17e0de48293ada7cc6fb550c805ff6` | 空 / 空 / 空 / 空 | 分离头 |
| M | `e940205240ba7640cb767ebcdf2f49bc308d039f` | 空 / 空 / 空 / 空 | 分离头 |

```text
git worktree add --detach /workspace/tmp/hrv.Q6SpjQ/A/src 3785413d42c53e312fdd984d6f38952a2bf049f2
git -C /workspace/tmp/hrv.Q6SpjQ/A/src rev-parse HEAD
git -C /workspace/tmp/hrv.Q6SpjQ/A/src status --porcelain
git -C /workspace/tmp/hrv.Q6SpjQ/A/src branch --show-current
/workspace/tasks/full-ctest-env.sh /workspace/tmp/hrv.Q6SpjQ/A/b /workspace/briefs/vv-int-hrv-p1-isolation.md
git worktree add --detach /workspace/tmp/hrv.Q6SpjQ/P1/src 4e048294db17e0de48293ada7cc6fb550c805ff6
git -C /workspace/tmp/hrv.Q6SpjQ/P1/src rev-parse HEAD
git -C /workspace/tmp/hrv.Q6SpjQ/P1/src status --porcelain
git -C /workspace/tmp/hrv.Q6SpjQ/P1/src branch --show-current
/workspace/tasks/full-ctest-env.sh /workspace/tmp/hrv.Q6SpjQ/P1/b /workspace/briefs/vv-int-hrv-p1-isolation.md
git worktree add --detach /workspace/tmp/hrv.Q6SpjQ/M/src e940205240ba7640cb767ebcdf2f49bc308d039f
git -C /workspace/tmp/hrv.Q6SpjQ/M/src rev-parse HEAD
git -C /workspace/tmp/hrv.Q6SpjQ/M/src status --porcelain
git -C /workspace/tmp/hrv.Q6SpjQ/M/src branch --show-current
/workspace/tasks/full-ctest-env.sh /workspace/tmp/hrv.Q6SpjQ/M/b /workspace/briefs/vv-int-hrv-p1-isolation.md
```

按 vv-brief 第 3 条，配置前、构建前和 CTest 前分别读取 full-ctest-env.sh 的 export 输出，按轮保存为 initial、effective 和 testenv 的 .sh 与 .json。保持 shim 优先，未使用绝对路径的构建或测试工具，设置 CCACHE_DISABLE=1，各端独立 CCACHE_DIR。CMakeCache 归档为 cache.txt 和 after-cache.txt。归一化仅替换各端的独立路径。

A/P1 归一化后各 801 个缓存键（含类型）逐值一致，配置和构建命令、恢复后的环境相同。M 也有 801 键，仅 CMAKE_NUMBER_OF_MAKEFILES:INTERNAL 不同（A/P1 112，M 119）。M 仅构建装配所需四个目标。归一化比较见 compare.log、cache.txt.diff.json、after-cache.txt.diff.json 和 versions.diff，后者另忽略动态库装载地址。

三端运行期公共值如下。PATH 仅列工具查找前缀，末尾沿用进程原 PATH。另以 PYTHONPATH 注入唯一的库外观察目录，HRV_ARCHIVE 和 TMPDIR 每轮独立。配置前的初始 CMAKE_PREFIX_PATH 和 LD_LIBRARY_PATH 也单列。

```text
CCACHE_DISABLE=1
CMAKE_BUILD_PARALLEL_LEVEL=2
CMAKE_CXX_COMPILER_LAUNCHER=
CMAKE_C_COMPILER_LAUNCHER=
CMAKE_PREFIX_PATH=/workspace/deps/jsoncons:/workspace/hdf5-mpi:/workspace/tools/env
LANG=C.UTF-8
LC_ALL=C.UTF-8
LC_CTYPE=C.UTF-8
LD_LIBRARY_PATH=/workspace/hdf5-mpi/lib:/workspace/tools/env/lib:/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib:/workspace/deps/istepcli-occt76/usr/lib:/workspace/prototypes/p1-mfem-thinlayer/deps/petsc/lib:/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu:/workspace/hdf5-serial/lib
LIBRARY_PATH=/workspace/tools/env/lib:/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu:/workspace/prototypes/p1-mfem-thinlayer/deps/petsc/lib:/workspace/hdf5-mpi/lib
OMP_NUM_THREADS=2
OMP_PROC_BIND=false
OPENBLAS_NUM_THREADS=1
PYTHONDONTWRITEBYTECODE=1
PATH=/workspace/tasks/shim:/workspace/tools/env/bin:<original>
initial.CMAKE_PREFIX_PATH=/workspace/deps/jsoncons:/workspace/tools/env
initial.LD_LIBRARY_PATH=/workspace/prototypes/p1-mfem-thinlayer/deps/petsc/lib:/workspace/hdf5-serial/lib
```

每端 `versions` 保存 cmake、ctest、ninja、cc、c++、mpiexec、ldd 的 --version、Python/h5py/NumPy 查询、模块配置、头文件版本及每个可执行文件的 ldd。工具和依赖查询均退出 0。

| 项目 | 有效值和依据 |
| --- | --- |
| 工具 | CMake / CTest 4.5.0，Ninja 1.12.1，GNU C/C++ 14.2.0，glibc 2.41，Release，C++20 |
| 后端 | MPI CXX 接口 3.1，mpiexec 为 Open MPI 5.0.11，MFEM 4.10.0（41000，MPI、PETSc ON，CUDA OFF），PETSc 3.26.1 |
| HDF5 | C/C++ 为并行 1.14.6，H5_HAVE_PARALLEL 已检测，libhdf5.so.310。Python 3.12.16，h5py 3.16.0 使用 HDF5 2.0.0，NumPy 2.5.5 |
| 导入和几何 | OCCT 7.6.3，jsoncons 1.4.0，Expat 2.10.0，assembly-capabilities.json 的 geometry=ON |
| 动态库 | libmpi.so.40 来自工具环境，libpetsc.so.3.26 来自 PETSc 前缀，libhdf5.so.310 来自 hdf5-mpi，libTKSTEP.so.7 / libTKCAF.so.7 来自 OCCT。配置有运行库搜索路径遮蔽警告，实际 ldd 无 not found |
| 缓存开关 | CHIPCAE_BUILD_TESTS、CHIPCAE_ENABLE_{HDF5,PETSC,MFEM,ECAD,MPI,JSONCONS,OCCT}、CHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE 全为 ON，CHIPCAE_RESULTS_PARALLEL_HDF5=1。GUI 和 Kokkos 关闭，未把其它模块缺注册提示计为本卡运行 |
| 注册依赖 | 配置时传入既有 PieceUnion 合成参考 JSON 及比较提交以满足无关注册依赖，未执行该比较或将该文件用作本卡运行结果 |

每端 binaries.json 记录绝对定位、执行位与全长 SHA-256，下列为哈希前 16 位。M 未要求的支持目标标为范围外。

| 可执行文件 | A | P1 | M |
| --- | --- | --- | --- |
| chipcae-import | 433c3f3aedd3a931 | 433c3f3aedd3a931 | dc723932cb7ed978 |
| chipcae-preview | a08d2743025cff19 | a08d2743025cff19 | b5dd18741bd6fc13 |
| chipcae-solve | 1d72a3fa9cfbbab9 | 3f43eaf2f7674899 | 83d64a17ba632847 |
| sp4_step_fixtures | 8ab0c2d7900aa7cd | 8ab0c2d7900aa7cd | 8ab0c2d7900aa7cd |
| fvm_case_loader_probe | e4d985bace07bc21 | e4d985bace07bc21 | 范围外 |
| chipcae_test_product_cli | d424ee0f2501505c | c9f930570a60e361 | 范围外 |
| chipcae_test_fvm_thermal | 6235e4411c247e18 | 8b7bc40da5f2fa75 | 范围外 |
| chipcae_test_fvm_elastic | 613569a50ec8da58 | 3b80b7a075b4b262 | 范围外 |
| mpiexec | 9c9c85cd0e9fdd9a | 9c9c85cd0e9fdd9a | 9c9c85cd0e9fdd9a |

### 清理前取证和追溯

外部 sitecustomize 使用 sys.setprofile，仅观察装配脚本。记录 run_item 的入参，在 _measured 的求解入口核资源，达标后返回原调用，在 tempfile.TemporaryDirectory.cleanup 入口同步复制整棵临时树。没有替换被测函数、输入、返回值或异常。自检在 2026-12-17T17:04:04+08:00，可用 9151900 KiB，load1=5.7。正常和抛异常各一轮，二者各两文件逐字节相同，异常原样传播，源目录均清理。证据见 self/PASS、self/observer.jsonl、self/defer。

库外 SHA256SUMS 索引根标识 `hrv.Q6SpjQ`，交接摘要记录完整归档路径。11 份清理前副本共 555 个文件，A 为 4 × 17，P1 为 4 × 94，M 为 3 × 37。identity.log、commits、stats、diff、diff3、gates 对应身份及静态差异。每轮 `端/archive/轮/observer.jsonl` 记录入口、各 solve 启动快照及原清理位置，同层 .sha256 保存逐文件哈希。归档内按原相对路径留存实际生成的 STEP、装配、材料、stack、case/profile、run_record.json 和 .md、result.json、cmd.txt、logs、manifest、VTKHDF、readback、events.bin。解码事件和复算 digest 放在临时树副本外。analysis.json 是各端只读核对结果。没有独立辅助复跑。W4 属于原 CTest 内部求解。

## 续做与偏离（引用，独立于本轮）

此前 `583b3638351dfcd8d99fa0d435ab944557d545e1` 的报告与 `5288e9c9d18773c55ca975d66133600dbde87946` 的只读复核保留在 Git 历史中。前次 M 为 `08d5f80525ba4a7169e9c56f2fa49721de869498`，复核时 M 为 `22bd8afb6e3223843cd97c01ad7ed1544dc3781f`。两者都没有专跑装配结果。前一轮 A 的标签实测 32 Passed、4 Failed、2 Skipped，退出 8，unit 通过，装配专跑三次均失败，M3 四项通过。P1 当时未运行。下表只留历史首错和定位，根目录为旧归档 `vv-int-hrv-p1-isolation-evidence`。

| 历史 A Failed | 原文或原因 | 旧日志 | 归属 |
| --- | --- | --- | --- |
| field_compare_fem_fvm | 缺 3-2-1 constrained_dofs=6 (3+2+1) | A/vv/stdout.log:52–63 | INT / M3 |
| field_compare_unit | real output destination is inside a git tree | A/vv/stdout.log:116–128 | INFRA / INT |
| real_case_crosscheck_cli | real output destination is inside a git tree | A/vv/stdout.log:209–227 | INFRA / INT |
| realcase_real_case_assembly | usage error: invalid or duplicate material id | A/vv/stdout.log:133–177、A/assembly-{1,2,3}/stdout.log | INT |

前次还跳过 vvccx_regen_l1 和 field_compare_outline_bbox，见旧 A/vv/ctest-temporary/LastTest.log。前次因通用停线提示中断。依本次简报修订及 [U-20261217-107]，跨模块红项入表后继续。本次只更新已有的唯一 README，未新增失败测试提交，未重写既有提交。首轮的配置尝试、失败记录和复核索引均留在原归档，未复用其构建、二进制或测试结果。

本轮重新隔离三个端点。未改源文件、测试、断言或注册。仅 Markdown 有差异，clang-format 23.1.5 的 -i 和 --dry-run --Werror 无适用文件。配置及构建临时目录与 CTest 临时目录分开。发现原临时根和系统默认临时根的父目录均有 .git 标记，故在首条 CTest 前统一选择另一处无该标记的独立临时根。两端选择一致，保留 `tools/vv/field_compare.py:384–388` 的原路径检查。历史红项不因新路径的结果而撤销。

<a id="commands"></a>

## 执行顺序、资源与完整命令（实测）

下列命令及列名保留不含用户名的公共构建路径，省略用户目录和无关环境。所有构建树、日志和临时输出在仓库外。配置与构建使用各自的 /tmp/hrv.Q6SpjQ/端/轮，CTest 的 TMPDIR 为 /var/tmp/hrv.Q6SpjQ/端/轮，归档根为 /workspace/tmp/hrv.Q6SpjQ/端/archive/轮。每端日志键 `端/轮` 对应 `端/logs/轮/`，含 cmd、pre、out、err、time、result，实跑另留 Testing/LastTest.log 和可用的 LastTestsFailed.log。原始命令、退出码及 stdout/stderr 分开存放。

时间为当地时间 UTC+8。启动前从 /proc/meminfo 与 /proc/loadavg 读取 MemAvailable 和一分钟负载。低于 4194304 KiB 或高于 6 暂缓，每 15 秒再查，内部求解每 10 秒再查。墙钟含共享队列等待，不含门前暂缓。RSS 列为 GNU time -v 的最大常驻集，另列约 100 ms 轮询子进程 VmHWM 的最大观测值。两种口径均非进程树相加。实跑子进程单个 VmRSS 超过 4096 MiB 时停止该进程，排队命令不终止。采样可能漏掉短峰。

| 端/轮 | 启动 | 可用 KiB | load1 | 退出 | 墙钟 s | RSS KiB | VmHWM KiB |
| --- | --- | --- | --- | --- | --- | --- | --- |
| A/config | 12-17 17:01:26 | 9003680 | 4.85 | 0 | 17.865 | 88888 | 89124 |
| A/build | 12-17 17:03:59 | 9363372 | 5.85 | 0 | 214.366 | 1201488 | 1201100 |
| A/Nall | 12-17 17:07:38 | 8091508 | 5.83 | 0 | 0.101 | 19276 | 208 |
| A/Nfilter | 12-17 17:07:38 | 8115572 | 5.83 | 0 | 0.101 | 19592 | 208 |
| A/vv | 12-17 17:07:38 | 8151108 | 5.83 | 8 | 140.014 | 956200 | 956760 |
| A/Npair | 12-17 17:10:13 | 8329424 | 5.49 | 0 | 0.101 | 18980 | 12 |
| A/unit | 12-17 17:10:13 | 8318764 | 5.49 | 0 | 43.096 | 73952 | 74192 |
| A/asm1 | 12-17 17:10:57 | 8067560 | 5.21 | 8 | 0.406 | 43816 | 27124 |
| A/asm2 | 12-17 17:10:57 | 8090624 | 5.21 | 8 | 0.302 | 44088 | 27024 |
| A/asm3 | 12-17 17:10:57 | 8063480 | 5.21 | 8 | 0.302 | 43776 | 27236 |
| A/Nm3 | 12-17 17:10:58 | 8039748 | 5.11 | 0 | 0.101 | 18960 | 252 |
| A/m3 | 12-17 17:10:58 | 8043792 | 5.11 | 0 | 458.311 | 1138468 | 1138340 |
| P1/config | 12-17 17:07:34 | 8221860 | 5.99 | 0 | 15.818 | 88756 | 89200 |
| P1/build | 12-17 17:07:49 | 8072268 | 5.78 | 0 | 215.735 | 1200540 | 1200688 |
| P1/Nall | 12-17 17:18:36 | 8368852 | 5.49 | 0 | 0.101 | 19740 | 188 |
| P1/Nfilter | 12-17 17:18:36 | 8369956 | 5.49 | 0 | 0.101 | 19812 | 192 |
| P1/vv | 12-17 17:18:37 | 8361896 | 5.49 | 8 | 447.582 | 956580 | 957072 |
| P1/Npair | 12-17 17:26:04 | 8052620 | 5.7 | 0 | 0.101 | 19564 | 24 |
| P1/unit | 12-17 17:26:04 | 8096572 | 5.7 | 0 | 43.346 | 73584 | 74120 |
| P1/asm1 | 12-17 17:26:48 | 8682428 | 4.99 | 0 | 18.451 | 225552 | 225552 |
| P1/asm2 | 12-17 17:27:06 | 8584544 | 5.16 | 0 | 18.753 | 225632 | 225632 |
| P1/asm3 | 12-17 17:27:25 | 8782276 | 4.95 | 0 | 19.372 | 225572 | 225572 |
| P1/Nm3 | 12-17 17:27:44 | 8755796 | 4.2 | 0 | 0.102 | 19664 | 1552 |
| P1/m3 | 12-17 17:27:44 | 8739996 | 4.2 | 0 | 446.68 | 1138516 | 1138236 |
| M/config | 12-17 17:11:25 | 8749452 | 5.65 | 0 | 16.432 | 92132 | 92332 |
| M/build | 12-17 17:11:42 | 8798112 | 5.52 | 0 | 214.351 | 1203576 | 1203288 |
| M/Nasm | 12-17 17:35:11 | 8986040 | 1.97 | 0 | 0.101 | 18924 | 24 |
| M/asm1 | 12-17 17:35:11 | 8977848 | 1.97 | 8 | 2.117 | 52352 | 51964 |
| M/asm2 | 12-17 17:35:14 | 8912576 | 1.97 | 8 | 2.016 | 52172 | 51992 |
| M/asm3 | 12-17 17:35:16 | 8909108 | 1.81 | 8 | 2.117 | 52368 | 52060 |

各轮未记录进程超限或被监控器终止。启动时钟、门前暂缓和命令墙钟分开记录。暂缓逐次原始快照见对应 `defer`，下表列配置、构建和 CTest 调用前的暂缓。内部求解的等待另见 P1 表及 observer.jsonl。

| 端/轮 | 采样次数 | 首次 | 末次 | 最小可用 KiB | 最大 load1 |
| --- | --- | --- | --- | --- | --- |
| A/build | 9 | 12-17T17:01:44 | 12-17T17:03:44 | 7799668 | 11.15 |
| A/Npair | 1 | 12-17T17:09:58 | 12-17T17:09:58 | 7832912 | 6.29 |

### 实际配置、构建、列名及运行命令

均在各端独立目录中执行。先 A 后 P1 再 M 指 CTest 顺序。构建按 A、P1、M 串行提交，资源门允许时下一端构建可与上一端的 CTest 重叠。全部命令经同一 shim 共享队列调度，单命令最多 -j2。

```text
$ cmake -S /workspace/tmp/hrv.Q6SpjQ/A/src -B /workspace/tmp/hrv.Q6SpjQ/A/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=/usr/bin/cc -DCMAKE_CXX_COMPILER=/usr/bin/c++ -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_PETSC=ON -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_OCCT=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON -DMFEM_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib/cmake/mfem -DPETSC_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/petsc -DCMAKE_MODULE_PATH=/workspace/petsc-finders -DHDF5_DIR=/workspace/hdf5-mpi/cmake -DOpenCASCADE_DIR=/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu/cmake/opencascade '-DCMAKE_PREFIX_PATH=/workspace/deps/jsoncons;/workspace/hdf5-mpi;/workspace/tools/env' -DCHIPCAE_REGION_UNION_CONVEX_REFERENCE=/workspace/tasks/diag-fvm-base-dm/baselines.json -DCHIPCAE_REGION_UNION_COMPARISON_BASE=881b6188493896b1583553aa7e378a540257c8b3 -DMPI_CXX_COMPILER=/workspace/tools/env/bin/mpicxx -DMPIEXEC_EXECUTABLE=/workspace/tools/env/bin/mpiexec
rc=0  # A/config
$ cmake --build /workspace/tmp/hrv.Q6SpjQ/A/b --target chipcae-import chipcae-preview chipcae-solve sp4_step_fixtures fvm_case_loader_probe chipcae_test_product_cli chipcae_test_fvm_thermal chipcae_test_fvm_elastic --parallel 2
rc=0  # A/build
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/A/b -N -L vv
rc=0  # A/Nall
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/A/b -N -L vv -E '^realcase_real_case_(thermal|warpage)$'
rc=0  # A/Nfilter
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/A/b -L vv -E '^realcase_real_case_(thermal|warpage)$' --output-on-failure -j2
rc=8  # A/vv
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/A/b -N -R '^realcase_real_case_(unit|assembly)$'
rc=0  # A/Npair
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/A/b -R '^realcase_real_case_unit$' --output-on-failure -j1
rc=0  # A/unit
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/A/b -R '^realcase_real_case_assembly$' -V -j1
rc=8  # A/asm1
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/A/b -R '^realcase_real_case_assembly$' -V -j1
rc=8  # A/asm2
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/A/b -R '^realcase_real_case_assembly$' -V -j1
rc=8  # A/asm3
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/A/b -N -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$'
rc=0  # A/Nm3
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/A/b -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$' --output-on-failure -j1
rc=0  # A/m3
$ cmake -S /workspace/tmp/hrv.Q6SpjQ/P1/src -B /workspace/tmp/hrv.Q6SpjQ/P1/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=/usr/bin/cc -DCMAKE_CXX_COMPILER=/usr/bin/c++ -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_PETSC=ON -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_OCCT=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON -DMFEM_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib/cmake/mfem -DPETSC_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/petsc -DCMAKE_MODULE_PATH=/workspace/petsc-finders -DHDF5_DIR=/workspace/hdf5-mpi/cmake -DOpenCASCADE_DIR=/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu/cmake/opencascade '-DCMAKE_PREFIX_PATH=/workspace/deps/jsoncons;/workspace/hdf5-mpi;/workspace/tools/env' -DCHIPCAE_REGION_UNION_CONVEX_REFERENCE=/workspace/tasks/diag-fvm-base-dm/baselines.json -DCHIPCAE_REGION_UNION_COMPARISON_BASE=881b6188493896b1583553aa7e378a540257c8b3 -DMPI_CXX_COMPILER=/workspace/tools/env/bin/mpicxx -DMPIEXEC_EXECUTABLE=/workspace/tools/env/bin/mpiexec
rc=0  # P1/config
$ cmake --build /workspace/tmp/hrv.Q6SpjQ/P1/b --target chipcae-import chipcae-preview chipcae-solve sp4_step_fixtures fvm_case_loader_probe chipcae_test_product_cli chipcae_test_fvm_thermal chipcae_test_fvm_elastic --parallel 2
rc=0  # P1/build
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/P1/b -N -L vv
rc=0  # P1/Nall
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/P1/b -N -L vv -E '^realcase_real_case_(thermal|warpage)$'
rc=0  # P1/Nfilter
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/P1/b -L vv -E '^realcase_real_case_(thermal|warpage)$' --output-on-failure -j2
rc=8  # P1/vv
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/P1/b -N -R '^realcase_real_case_(unit|assembly)$'
rc=0  # P1/Npair
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/P1/b -R '^realcase_real_case_unit$' --output-on-failure -j1
rc=0  # P1/unit
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/P1/b -R '^realcase_real_case_assembly$' -V -j1
rc=0  # P1/asm1
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/P1/b -R '^realcase_real_case_assembly$' -V -j1
rc=0  # P1/asm2
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/P1/b -R '^realcase_real_case_assembly$' -V -j1
rc=0  # P1/asm3
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/P1/b -N -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$'
rc=0  # P1/Nm3
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/P1/b -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$' --output-on-failure -j1
rc=0  # P1/m3
$ cmake -S /workspace/tmp/hrv.Q6SpjQ/M/src -B /workspace/tmp/hrv.Q6SpjQ/M/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=/usr/bin/cc -DCMAKE_CXX_COMPILER=/usr/bin/c++ -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_PETSC=ON -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_OCCT=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON -DMFEM_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib/cmake/mfem -DPETSC_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/petsc -DCMAKE_MODULE_PATH=/workspace/petsc-finders -DHDF5_DIR=/workspace/hdf5-mpi/cmake -DOpenCASCADE_DIR=/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu/cmake/opencascade '-DCMAKE_PREFIX_PATH=/workspace/deps/jsoncons;/workspace/hdf5-mpi;/workspace/tools/env' -DCHIPCAE_REGION_UNION_CONVEX_REFERENCE=/workspace/tasks/diag-fvm-base-dm/baselines.json -DCHIPCAE_REGION_UNION_COMPARISON_BASE=881b6188493896b1583553aa7e378a540257c8b3 -DMPI_CXX_COMPILER=/workspace/tools/env/bin/mpicxx -DMPIEXEC_EXECUTABLE=/workspace/tools/env/bin/mpiexec
rc=0  # M/config
$ cmake --build /workspace/tmp/hrv.Q6SpjQ/M/b --target chipcae-import chipcae-preview chipcae-solve sp4_step_fixtures --parallel 2
rc=0  # M/build
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/M/b -N -R '^realcase_real_case_assembly$'
rc=0  # M/Nasm
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/M/b -R '^realcase_real_case_assembly$' -V -j1
rc=8  # M/asm1
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/M/b -R '^realcase_real_case_assembly$' -V -j1
rc=8  # M/asm2
$ ctest --test-dir /workspace/tmp/hrv.Q6SpjQ/M/b -R '^realcase_real_case_assembly$' -V -j1
rc=8  # M/asm3
```

### 全部 CTest 列名输出

按原顺序逐份列出。测试编号、名称、顺序、空行及总计照录，各次 stderr 均为空。原始字节及校验值在库外。

`A/Nall`，stdout SHA-256 `af800ac9d7a75b5a7e7dc92413082f3a9105dd8897a5b42955d5ea60883870b2`

```text
Test project /workspace/tmp/hrv.Q6SpjQ/A/b
  Test #360: vv_f1130_rehearsal_unit
  Test #361: vv_ctest_skip_audit_unit
  Test #362: vv_n21_ci_ledger_unit
  Test #363: gci_ref_literature
  Test #364: gci_ref_closed_form_vs_iterative
  Test #365: gci_ref_power_law_mms
  Test #366: gci_ref_poisson_mms
  Test #367: gci_ref_p_gates_b156159f
  Test #368: gci_ref_failure_branches
  Test #369: error_report_residual_multiplicative
  Test #370: error_report_sidecar_negative
  Test #371: vv_mac_highmem_accept_unit
  Test #372: vvccx_reference_json
  Test #373: vvccx_regen_l1
  Test #388: bimetal_timoshenko
  Test #389: bimetal_fem_vem_timoshenko
  Test #390: cutbim_cut_bimetal
  Test #393: f1130_uncut_cli_e2e
  Test #394: f1130_uncut_cli_records
  Test #395: vv_q2ref_cli
  Test #396: vv_q2ref_mesh_errors
  Test #397: vv_q2ref_point_exact
  Test #398: vv_q2ref_richardson_dual
  Test #399: vv_q2ref_same_point_pv
  Test #400: field_compare_fem_fvm
  Test #401: field_compare_outline_bbox
  Test #402: field_compare_ranks
  Test #403: field_compare_unit
  Test #405: vv_fvm_warpage_scheme_a_unit
  Test #446: odbcli_odbpp_cli_e2e
  Test #458: real_case_crosscheck_cli
  Test #459: real_case_crosscheck_gci
  Test #460: realcase_real_case_assembly
  Test #461: realcase_real_case_thermal
  Test #462: realcase_real_case_unit
  Test #463: realcase_real_case_warpage
  Test #477: synth_board_gen_geometry
  Test #478: synth_board_gen_params_table
  Test #479: synth_board_gen_errors
  Test #480: synth_board_gen_import_readback

Total Tests: 40
```

`A/Nfilter`，stdout SHA-256 `2665f61d796615e67a77633eb4ae081eea4e90b4d5c7e4d3f95417c8aae18b24`

```text
Test project /workspace/tmp/hrv.Q6SpjQ/A/b
  Test #360: vv_f1130_rehearsal_unit
  Test #361: vv_ctest_skip_audit_unit
  Test #362: vv_n21_ci_ledger_unit
  Test #363: gci_ref_literature
  Test #364: gci_ref_closed_form_vs_iterative
  Test #365: gci_ref_power_law_mms
  Test #366: gci_ref_poisson_mms
  Test #367: gci_ref_p_gates_b156159f
  Test #368: gci_ref_failure_branches
  Test #369: error_report_residual_multiplicative
  Test #370: error_report_sidecar_negative
  Test #371: vv_mac_highmem_accept_unit
  Test #372: vvccx_reference_json
  Test #373: vvccx_regen_l1
  Test #388: bimetal_timoshenko
  Test #389: bimetal_fem_vem_timoshenko
  Test #390: cutbim_cut_bimetal
  Test #393: f1130_uncut_cli_e2e
  Test #394: f1130_uncut_cli_records
  Test #395: vv_q2ref_cli
  Test #396: vv_q2ref_mesh_errors
  Test #397: vv_q2ref_point_exact
  Test #398: vv_q2ref_richardson_dual
  Test #399: vv_q2ref_same_point_pv
  Test #400: field_compare_fem_fvm
  Test #401: field_compare_outline_bbox
  Test #402: field_compare_ranks
  Test #403: field_compare_unit
  Test #405: vv_fvm_warpage_scheme_a_unit
  Test #446: odbcli_odbpp_cli_e2e
  Test #458: real_case_crosscheck_cli
  Test #459: real_case_crosscheck_gci
  Test #460: realcase_real_case_assembly
  Test #461: realcase_real_case_unit
  Test #475: synth_board_gen_geometry
  Test #476: synth_board_gen_params_table
  Test #477: synth_board_gen_errors
  Test #478: synth_board_gen_import_readback

Total Tests: 38
```

`A/Npair`，stdout SHA-256 `18c878ada0022bbdb067fa60f021130a65346b14593a129c5d492dfef9d632ef`

```text
Test project /workspace/tmp/hrv.Q6SpjQ/A/b
  Test #460: realcase_real_case_assembly
  Test #462: realcase_real_case_unit

Total Tests: 2
```

`A/Nm3`，stdout SHA-256 `509221945a66a15dee8db182e1a1fa9d18cba8d9286e132f10fb6f05e44b038c`

```text
Test project /workspace/tmp/hrv.Q6SpjQ/A/b
  Test  #50: solve_fvm_thermal
  Test  #55: solve_fvm_elastic
  Test #306: solve_fvm_default_amg
  Test #404: fvm_fvm_case_e2e

Total Tests: 4
```

`P1/Nall`，stdout SHA-256 `6b08fbac223338f3006c263b0367608fe6c43bfb80ad442eb1fcc8bc54d7459c`

```text
Test project /workspace/tmp/hrv.Q6SpjQ/P1/b
  Test #360: vv_f1130_rehearsal_unit
  Test #361: vv_ctest_skip_audit_unit
  Test #362: vv_n21_ci_ledger_unit
  Test #363: gci_ref_literature
  Test #364: gci_ref_closed_form_vs_iterative
  Test #365: gci_ref_power_law_mms
  Test #366: gci_ref_poisson_mms
  Test #367: gci_ref_p_gates_b156159f
  Test #368: gci_ref_failure_branches
  Test #369: error_report_residual_multiplicative
  Test #370: error_report_sidecar_negative
  Test #371: vv_mac_highmem_accept_unit
  Test #372: vvccx_reference_json
  Test #373: vvccx_regen_l1
  Test #388: bimetal_timoshenko
  Test #389: bimetal_fem_vem_timoshenko
  Test #390: cutbim_cut_bimetal
  Test #393: f1130_uncut_cli_e2e
  Test #394: f1130_uncut_cli_records
  Test #395: vv_q2ref_cli
  Test #396: vv_q2ref_mesh_errors
  Test #397: vv_q2ref_point_exact
  Test #398: vv_q2ref_richardson_dual
  Test #399: vv_q2ref_same_point_pv
  Test #400: field_compare_fem_fvm
  Test #401: field_compare_outline_bbox
  Test #402: field_compare_ranks
  Test #403: field_compare_unit
  Test #405: vv_fvm_warpage_scheme_a_unit
  Test #446: odbcli_odbpp_cli_e2e
  Test #458: real_case_crosscheck_cli
  Test #459: real_case_crosscheck_gci
  Test #460: realcase_real_case_assembly
  Test #461: realcase_real_case_thermal
  Test #462: realcase_real_case_unit
  Test #463: realcase_real_case_warpage
  Test #477: synth_board_gen_geometry
  Test #478: synth_board_gen_params_table
  Test #479: synth_board_gen_errors
  Test #480: synth_board_gen_import_readback

Total Tests: 40
```

`P1/Nfilter`，stdout SHA-256 `1777972f27252d7f54ed03f37e29bc4ff9c1de04816ca427987a85d429a3b797`

```text
Test project /workspace/tmp/hrv.Q6SpjQ/P1/b
  Test #360: vv_f1130_rehearsal_unit
  Test #361: vv_ctest_skip_audit_unit
  Test #362: vv_n21_ci_ledger_unit
  Test #363: gci_ref_literature
  Test #364: gci_ref_closed_form_vs_iterative
  Test #365: gci_ref_power_law_mms
  Test #366: gci_ref_poisson_mms
  Test #367: gci_ref_p_gates_b156159f
  Test #368: gci_ref_failure_branches
  Test #369: error_report_residual_multiplicative
  Test #370: error_report_sidecar_negative
  Test #371: vv_mac_highmem_accept_unit
  Test #372: vvccx_reference_json
  Test #373: vvccx_regen_l1
  Test #388: bimetal_timoshenko
  Test #389: bimetal_fem_vem_timoshenko
  Test #390: cutbim_cut_bimetal
  Test #393: f1130_uncut_cli_e2e
  Test #394: f1130_uncut_cli_records
  Test #395: vv_q2ref_cli
  Test #396: vv_q2ref_mesh_errors
  Test #397: vv_q2ref_point_exact
  Test #398: vv_q2ref_richardson_dual
  Test #399: vv_q2ref_same_point_pv
  Test #400: field_compare_fem_fvm
  Test #401: field_compare_outline_bbox
  Test #402: field_compare_ranks
  Test #403: field_compare_unit
  Test #405: vv_fvm_warpage_scheme_a_unit
  Test #446: odbcli_odbpp_cli_e2e
  Test #458: real_case_crosscheck_cli
  Test #459: real_case_crosscheck_gci
  Test #460: realcase_real_case_assembly
  Test #461: realcase_real_case_unit
  Test #475: synth_board_gen_geometry
  Test #476: synth_board_gen_params_table
  Test #477: synth_board_gen_errors
  Test #478: synth_board_gen_import_readback

Total Tests: 38
```

`P1/Npair`，stdout SHA-256 `8631664bd9c2f74a458c3a558374b953e225a3048ded15bc808b473ab883d8e2`

```text
Test project /workspace/tmp/hrv.Q6SpjQ/P1/b
  Test #460: realcase_real_case_assembly
  Test #462: realcase_real_case_unit

Total Tests: 2
```

`P1/Nm3`，stdout SHA-256 `ae8fd12ae5646b3c179b5f59c803558865b7fcc43f2a5009a89422c778394330`

```text
Test project /workspace/tmp/hrv.Q6SpjQ/P1/b
  Test  #50: solve_fvm_thermal
  Test  #55: solve_fvm_elastic
  Test #306: solve_fvm_default_amg
  Test #404: fvm_fvm_case_e2e

Total Tests: 4
```

`M/Nasm`，stdout SHA-256 `abf76ab857ce88e30c69697873f6e7be9177951312d25f51d2029e423a79401b`

```text
Test project /workspace/tmp/hrv.Q6SpjQ/M/b
  Test #470: realcase_real_case_assembly

Total Tests: 1
```

## 附录 · A 到 P1 逐块差异（读码）

下列补丁只去除空白上下文行的单个空格以适配 Markdown。原始字节见归档 `diff`。

```diff
diff --git a/tests/integration/real_case_e2e/test_real_case_assembly.py b/tests/integration/real_case_e2e/test_real_case_assembly.py
index ab9bbf16..3925c83b 100644
--- a/tests/integration/real_case_e2e/test_real_case_assembly.py
+++ b/tests/integration/real_case_e2e/test_real_case_assembly.py
@@ -26,6 +26,8 @@ def assembly_params(root, source):
             table["columns"] = {key: values[:1] for key, values in table["columns"].items()}
             table.update(interpolation="constant", extrapolation="clamp")
     for name in ("fr4_eq", "copper"):
+        if any(material["id"] == name for material in library["materials"]):
+            continue
         library["materials"].append(dict(copy.deepcopy(library["materials"][0]), id=name))
     write_json(root / "materials.json", library)
     subprocess.run([importer, str(root / "board.xml"), "-o", str(root / "board.stack.json"),
@@ -41,6 +43,7 @@ def assembly_params(root, source):
     write_json(root / "assembly.json", document)
     return {"case_id": "generated-assembly", "data_class": "synthetic",
             "input": str(root / "assembly.json"), "material_map": None, "materials": None,
+            "linear": {"preconditioner": "gamg", "rtol": 1e-12},
             "mesh": {"nx": 4, "ny": 4, "levels": 0, "max_ratio": 100, "min_elems_per_layer": 1}}


diff --git a/tests/integration/real_case_e2e/test_real_case_unit.py b/tests/integration/real_case_e2e/test_real_case_unit.py
index 729fe527..2b7b58fb 100644
--- a/tests/integration/real_case_e2e/test_real_case_unit.py
+++ b/tests/integration/real_case_e2e/test_real_case_unit.py
@@ -2964,6 +2964,143 @@ class AssemblyPartsAreBoxes(unittest.TestCase):
         self.assertEqual(raised.exception.args, ("footprint",))


+import test_real_case_assembly as assembly_fixture
+
+
+def assembly_single_temperature_material(material):
+    """Expected fixture content, derived from the input library, not generated output."""
+    expected = copy.deepcopy(material)
+    for section in ("elastic", "thermal_expansion"):
+        table = material[section]["table"]
+        expected[section]["table"] = {
+            **table, "temperatures": [table["temperatures"][0]],
+            "columns": {key: [values[0]] for key, values in table["columns"].items()},
+            "interpolation": "constant", "extrapolation": "clamp",
+        }
+    return expected
+
+
+class AssemblyFixtureAcceptance(unittest.TestCase):
+    def setUp(self):
+        temporary = tempfile.TemporaryDirectory(prefix="assembly-fixture-unit-")
+        self.addCleanup(temporary.cleanup)
+        self.root = Path(temporary.name)
+        self.source = self.root / "source"
+        self.fixture = self.root / "fixture"
+        self.fixture.mkdir()
+        self.library_path = self.source / "schema/examples/fcbga_demo.materials.json"
+        self.library = read_json(SOURCE / "schema/examples/fcbga_demo.materials.json")
+        write_json(self.library_path, self.library)
+        board = self.source / "tests/integration/ecad/data/board_2layer.xml"
+        board.parent.mkdir(parents=True)
+        shutil.copyfile(SOURCE / "tests/integration/ecad/data/board_2layer.xml", board)
+        self.generator = self.root / "step-generator"
+        self.importer = self.root / "board-importer"
+        self.generator.touch()
+        self.importer.touch()
+
+    def make_params(self):
+        # Only external CAD generation/import is replaced. All fixture JSON and
+        # library transformations run through the real assembly_params function.
+        def generate_or_import(argv, **kwargs):
+            if argv[0] == str(self.generator):
+                for part in ("lid", "stiffener"):
+                    (Path(argv[1]) / (part + ".step")).write_text("synthetic STEP placeholder")
+            elif argv[0] == str(self.importer):
+                write_json(Path(argv[argv.index("-o") + 1]),
+                           {"layers": [{"name": "bottom"}, {"name": "top"}]})
+            else:
+                raise AssertionError(f"unexpected fixture subprocess: {argv}")
+            return subprocess.CompletedProcess(argv, 0)
+
+        with patch.dict(os.environ, {"SP4_FIXTURE_GENERATOR": str(self.generator),
+                                     "CHIPCAE_IMPORT_EXE": str(self.importer)}), \
+                patch.object(assembly_fixture.subprocess, "run", side_effect=generate_or_import):
+            params = assembly_fixture.assembly_params(self.fixture, self.source)
+        self.assertIsInstance(params, dict)
+        return params
+
+    def test_demo_library_adds_only_missing_fr4_eq(self):
+        self.make_params()
+        materials = read_json(self.fixture / "materials.json")["materials"]
+        ids = [material["id"] for material in materials]
+        self.assertEqual(ids, [material["id"] for material in self.library["materials"]] + ["fr4_eq"])
+        self.assertEqual(ids.count("copper"), 1)
+        self.assertEqual(ids.count("fr4_eq"), 1)
+        expected_fr4 = assembly_single_temperature_material(self.library["materials"][0])
+        expected_fr4["id"] = "fr4_eq"
+        self.assertEqual(materials[-1], expected_fr4)
+
+    def test_demo_copper_preserves_original_content_after_temperature_truncation(self):
+        original = next(material for material in self.library["materials"]
+                        if material["id"] == "copper")
+        expected = assembly_single_temperature_material(original)
+        self.make_params()
+        copper = [material for material in read_json(self.fixture / "materials.json")["materials"]
+                  if material["id"] == "copper"]
+        self.assertEqual(copper, [expected])
+
+    def test_existing_fr4_eq_and_copper_keep_order_count_and_all_content(self):
+        fr4 = copy.deepcopy(self.library["materials"][0])
+        fr4.update(id="fr4_eq", density=1810, conductivity=0.42)
+        copper = copy.deepcopy(self.library["materials"][-1])
+        copper.update(density=8900, conductivity=390)
+        self.library["materials"] = [fr4, copper]
+        write_json(self.library_path, self.library)
+        expected = [assembly_single_temperature_material(material) for material in (fr4, copper)]
+        self.make_params()
+        actual = read_json(self.fixture / "materials.json")["materials"]
+        self.assertEqual(len(actual), 2)
+        self.assertEqual([material["id"] for material in actual], ["fr4_eq", "copper"])
+        self.assertEqual(actual, expected)
+
+    def test_material_id_matching_is_case_sensitive(self):
+        self.library["materials"][-1]["id"] = "Copper"
+        write_json(self.library_path, self.library)
+        self.make_params()
+        ids = [material["id"] for material in read_json(self.fixture / "materials.json")["materials"]]
+        self.assertEqual(ids, [material["id"] for material in self.library["materials"]]
+                         + ["fr4_eq", "copper"])
+        self.assertEqual(ids.count("Copper"), 1)
+        self.assertEqual(ids.count("copper"), 1)
+
+    def test_linear_is_exact_gamg_contract_without_iteration_override(self):
+        params = self.make_params()
+        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
+        self.assertNotIn("max_iter", params["linear"])
+
+    def test_generated_assembly_params_validate_with_np1_np2_and_repeat(self):
+        params = self.make_params()
+        resolved = driver._validate("assembly", params, self.root / "outputs", [1, 2], 2)
+        self.assertEqual(resolved["input"], (self.fixture / "assembly.json").resolve())
+        self.assertEqual(resolved["materials"], (self.fixture / "materials.json").resolve())
+        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
+
+
+class AssemblyExpectedMaterialsAcceptance(unittest.TestCase):
+    def test_region_only_layer_with_default_board_body(self):
+        stack = {"layers": [{"regions": [{"material": "fr4_eq"}, {"material": "copper"}]}]}
+        self.assertEqual(driver._expected_materials(stack, []), {"fr4_eq", "copper"})
+
+    def test_explicit_board_regions_deduplicate_materials(self):
+        stack = {"layers": [{"body": "board", "regions": [
+            {"material": "copper"}, {"material": "fr4_eq"}, {"material": "copper"}]}]}
+        self.assertEqual(driver._expected_materials(stack, []), {"fr4_eq", "copper"})
+
+    def test_layer_material_takes_precedence_over_regions(self):
+        stack = {"layers": [{"material": "board_mat", "regions": [{"material": "region_mat"}]}]}
+        self.assertEqual(driver._expected_materials(stack, []), {"board_mat"})
+
+    def test_non_board_layers_are_excluded_but_requested_parts_are_included(self):
+        stack = {"layers": [
+            {"body": "lid", "material": "excluded_layer"},
+            {"body": "stiffener", "regions": [{"material": "excluded_region"}]},
+            {"material": "board_mat"},
+        ]}
+        parts = [{"material": "part_mat"}, {"material": "part_mat"}]
+        self.assertEqual(driver._expected_materials(stack, parts), {"board_mat", "part_mat"})
+
+
 if __name__ == "__main__":
     # Keep passing counts and dependency skips within CTest's 1024-byte CI output limit.
     unittest.main(argv=[sys.argv[0]], verbosity=1)
diff --git a/tools/vv/real_case_e2e.py b/tools/vv/real_case_e2e.py
index 1142d3d2..cf16f66a 100644
--- a/tools/vv/real_case_e2e.py
+++ b/tools/vv/real_case_e2e.py
@@ -1051,7 +1051,10 @@ def _expected_materials(stack, parts):
     materials = {p["material"] for p in parts}
     for layer in stack["layers"]:
         if layer.get("body", "board") == "board":
-            materials.add(layer["material"])
+            if "material" in layer:
+                materials.add(layer["material"])
+            else:
+                materials.update(region["material"] for region in layer.get("regions", []))
     return materials
```

<a id="limits"></a>

## 观察结果、证据缺口与待裁定事项

**观察结果**　A 到 P1 的唯一提交是 #483。A 四次遇到重复 copper，P1 四次得到 pass。标签逐名比较仅装配转绿，无新增红、缺注册或原通过项退化。既有事件断言仍红，两项跳过。两端各四项 M3 通过。独立 M 三次均在 M2 预览阶段失败。

**证据缺口**　A 未到达求解，无法比较两端迭代、数值、预条件子效果或性能。M 的失败信息未区分预算与 max_ratio，归因待定位。M 无求解数据。P1 的成功事件未给 KSP reason 编号。T_cell 未提供，Rigid321 的 U_mean 仅作诊断。材料为示意值，真实板、Mac 未验证。没有 GPU 或全套 CTest 结果。

**待裁定**　旧简报第 10 条同时要求只差 P1 和确认树头为开工时 origin/main，两项在本次固定对象上无法同时满足。按 #497 裁定及 release-after: ruling，HOLD 保持，比较口径与解除须由首席和 vv 另行书面裁定。未写回 #497，未触发 N3/RB-1 或下游恢复。依 12 月 17 日关闭裁定，FVM 力学交叉验证不重启。
