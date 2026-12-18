# 应用缺省预算：第 0 步影响盘点

状态：`BRIEF-CHANGE-REQUEST`，停止实施，等待冻结测试裁定。

本次检查基于 `de39a311b2d6acb437e61b656809c31bd3a4d076`，其父提交与当前
`origin/main` 均为 `ccf4c2be732831d97ab966182d9a8b254094d171`。brief 指定的
`fca9cc12` 之后已有 #535；本卡没有重置或迁移基线。`de39a311` 只添加了失败验收测试、
冻结 API 和最小编译桩；默认模型仍是未测量的占位值，不能作为产品内存系数。

## 已确认的阻塞项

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

## 其他已检查项与剩余盘点

| 项目 | 当前结论 |
| --- | --- |
| `tests/solve/test_n8_geometry.py` | 预算断言不受影响：预览显式传 `--cell-budget`，求解生成的 case 显式写 `mesh.cell_budget`。 |
| `tests/integration/mesh_p1/preview_thickness_levels.cpp` | 预算断言不受影响：应用命令显式给预算。 |
| `tests/unit/region_ls/test_mesh_hash_preview_np.py`、`tests/integration/mesh_p1/mesh_digest.py` | 比较网格摘要，不是包含预算字段的 JSON 哈希；但应用调用未给预算，I24 E1 仍要求固定环境，不能据此宣称机器无关。 |
| `tests/integration/mesh_p1/coarse_eq_cap.cpp` | 库测试显式设置预算；预览调用未给预算，仍须按 E1 盘点并裁定环境固定。 |
| `tests/integration/fvm_case_e2e/fvm_case_util.py` | 已核对的生成器显式写预算；尚未逐一展开全部调用方、注册及 CI，不能认定整个目录不受影响。 |
| 其他冻结测试、golden、CI | 全量盘点未完成；发现上述阻塞后按第 0 步停止，不把局部检查当成全部通过。 |

## 测量与产品限制

第 0 步未放行，未开始三个规模的 preview/FVM/力学 RSS 测量、模型拟合或粗层直接解阶段
测量；没有实测系数、残差、余量表或建议粗层上限。不得将测试占位模型称为拟合模型。
既有 `rb1-step-memory-profile/result.md` 报告没有复现 1177 MiB，未运行求解，并指出
`56×44×15` 实际为 36960；该报告不能充当本卡要求的三档求解测量。

桌面端 `desktop/document/CaseDocument.cpp` 仍显式写 50000，属于本卡禁止修改范围；
未来完成应用缺省推导也不会改变这类显式预算。库层预算和 `coarse_eq_cap` 默认值仍为 50000。

## 恢复实施所需变更

`BRIEF-CHANGE-REQUEST`：请首席先书面裁定上述预算断言的环境固定方式及 stderr 冻结
断言的迁移方式，并调整允许文件或分派前置修复。环境固定应保留所有既有断言；stderr
迁移不能由本卡自行选择，也不能以关闭必需日志代替。基线使用 `ccf4c2be` 也需明确。
裁定后继续完成全量 E1 盘点，再执行测量、实现与相关测试。

本次仅新增本盘点文档；未运行构建、CTest 或 K9 复核，没有新增通过证据。此前测试提交的
RED 结果保持原状。全量 CTest 留给 CI，遵循本次用户的相关测试运行限制。
