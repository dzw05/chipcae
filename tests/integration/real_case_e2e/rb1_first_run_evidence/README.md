# RB-1 首跑取证：box 合成基线未通过

记录日期：2026-12-13（Asia/Shanghai）。执行地点：box，仅前置核对与合成基线；首席选定的真实运行地点为 Mac，本次未执行 Mac 步骤。本轮 box 合成基线失败，未进入 Mac；本文不构成真实板首跑通过或失败证据。

## 确认树与批准引用

**实测**：本次 resume 开工 HEAD 为 `390bcfbec828ec36c5866305ee7b7a8f6ca8bda6`，工作树为空；`git fetch origin` 退出 0，冻结 fetched origin/main 完整确认 SHA 为 `2985071ace6abbc96e6e05acb642d40bf5ec0971`。为此 SHA 新建普通 detached 源码检出与 Release 构建目录，源码状态为空，未拼入未合入分支。运行中不换 SHA。

此前证据提交为 `0adbd190654c2823a683d8532663be278f0e772d`，其 box 合成基线针对 `0b975188babe4a21d5004570358cca0da7b7f010`；历史日志保留，本轮不以旧 SHA 的结果代替新确认树验收。#493 已由既有 merge 提交带入本分支，本次不改驱动或测试。

| 前置 | 结论与证据 |
| --- | --- |
| P1 HOLD 解除 | 满足证据替代条件，未声称合入。GitHub 查询该 head 的所有状态 PR 返回空列表；当前分支提交 `8fd0e70e47c2ce917ee7b930889c9a0ca1771114` 相对 origin/main 仅含允许的 HOLD README。结论原文：“HOLD 可解除。真实板未验证。Mac 未验证。”首席在 `lead-1213-1430.md`，12-13 20:25 亦确认 HRV 通过。结论为引用，分支范围为本轮实测。 |
| P2 批准与提前告知 | **已有告知并获确认的记录**。引用 `lead-1213-1430.md`，12-13 22:56：“首席告知并获 Zhiwei 确认（原文 22:54「现在就可以了，今晚上 mac 也可以跑一整夜。」）”。同条列出构建、合成 ctest、三条真实运行、预计时长与内存，并要求使用 #493 开关；未显式写明“四项”及是否含 np=2，严格 P2 完整口径尚未闭合，np=2 不视为获批。未直接读取批准原消息，未代写告知。 |
| P3 上游提交 | #477、#483、#487 对 fetched origin/main 的三次祖先检查均退出 0；#493 对 HEAD 的祖先检查亦退出 0。 |
| P4 输入 | 原 box 输入基线重新校验一致；两份 params 无 `accept_b_tier` 键。没有 Mac 传输核验、路径翻译后基线或装配布局核验，整体未满足。真实输入及其哈希只留本地。 |
| P5/P6 Mac 工具链与资源 | 尚无本卡可用的、首席指定的 Mac 执行会话或返回记录，未访问 Mac，未核实依赖、资源和竞争工作流。 |
| P7 确认树 | 新 box 源码检出为上述确认 SHA；Mac 新源码树与构建目录尚未建立。 |

**引用**：`lead-1213-1430.md`，12-13 14:57 选择 Mac 卡、box 留作储备；22:56 指定由首席通道启动。**实测**：本轮 box 进程采样未发现真实驱动或记录器活线；不作持续空闲证明。

```bash
git merge-base --is-ancestor 4c9b1aa3bed903e05b5f654538fa32188033c2b5 origin/main
git merge-base --is-ancestor 4e048294db17e0de48293ada7cc6fb550c805ff6 origin/main
git merge-base --is-ancestor 0b6f1b0e6f1fb6e3156fad42b2c338c7c52c9bf3 origin/main
git merge-base --is-ancestor 2985071ace6abbc96e6e05acb642d40bf5ec0971 HEAD
```

以上分别对应 #477、#483、#487、#493，退出码均为 0，无输出。

## box Release 合成基线

本轮只复用既有驱动、测试、断言与注册；#493 的回归覆盖包含在既有 unit 项中。没有另加失败验收提交，没有新增脚本、夹具或测试。`SRC` 为本轮冻结 SHA 的新检出，`BUILD` 为本轮新建 box 构建目录。依赖变量指向既有安装与源码缓存；`REFERENCE_SOLVE`、`REFERENCE_SHA` 仅供既有 PieceUnion 配置，不运行该测试。

```bash
eval "$("$FULL_CTEST_ENV" "$BUILD" "$BRIEF")"
export PATH="$SHIM_DIR:$PATH"
export LD_LIBRARY_PATH="$PETSC_LIB:${LD_LIBRARY_PATH:-}"
cmake -S "$SRC" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_BUILD_TESTS=ON \
  -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_HDF5=ON \
  -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ENABLE_ECAD=ON \
  -DCHIPCAE_ENABLE_OCCT=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON \
  -DMFEM_DIR="$MFEM_DIR" \
  -DMPI_C_COMPILER="$MPICC" -DMPI_CXX_COMPILER="$MPICXX" \
  -DMPIEXEC_EXECUTABLE="$MPIEXEC" -DPython3_EXECUTABLE="$PYTHON" \
  -DCMAKE_PREFIX_PATH="$DEP_PREFIXES" \
  -DFETCHCONTENT_SOURCE_DIR_CLIPPER2="$CLIPPER2_SOURCE" \
  -DFETCHCONTENT_SOURCE_DIR_EXPAT="$EXPAT_SOURCE" \
  -DFETCHCONTENT_SOURCE_DIR_MINIZ="$MINIZ_SOURCE" \
  -DFETCHCONTENT_SOURCE_DIR_YAML-CPP="$YAML_CPP_SOURCE" \
  -DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE="$REFERENCE_SOLVE" \
  -DCHIPCAE_REGION_UNION_COMPARISON_BASE="$REFERENCE_SHA"
cmake --build "$BUILD" --target chipcae-import chipcae-preview chipcae-solve sp4_step_fixtures -j2
ctest --test-dir "$BUILD" -N -R '^realcase_real_case_(unit|thermal|warpage|assembly)$'
ctest --test-dir "$BUILD" -R '^realcase_real_case_(unit|thermal|warpage|assembly)$' --output-on-failure -j1
```

**实测**：本轮 Release 配置与所列目标构建均退出 0，构建完成记录为 23:04:22。Qt AUTOGEN 与库搜索路径警告留在配置日志；未修环境或压警告。完整环境、命令、时间戳和输出留本地 `resume-2985071a/RB1-mac-record.md`、`box-configure.log`、`box-build.log`、`box-ctest-list.log`、`box-ctest.log`。

**实测**：注册核对退出 0，恰好四项；以下只将构建路径替换为变量：

```text
Test project $BUILD
  Test #461: realcase_real_case_assembly
  Test #462: realcase_real_case_thermal
  Test #463: realcase_real_case_unit
  Test #464: realcase_real_case_warpage

Total Tests: 4
```

**实测**：本轮 CTest 执行退出 **8**，三项 Passed、一项 Failed，零跳过或未运行；unit 内运行 212 个测试，有两处失败。以下为原始状态行及汇总摘录；时间仅属合成测试：

```text
Test project $BUILD
1/4 Test #461: realcase_real_case_assembly ......   Passed   21.62 sec
2/4 Test #462: realcase_real_case_thermal .......   Passed    9.22 sec
3/4 Test #463: realcase_real_case_unit ..........***Failed  406.14 sec
4/4 Test #464: realcase_real_case_warpage .......   Passed   16.86 sec
75% tests passed, 1 tests failed out of 4
Total Test time (real) = 453.88 sec
```

两处失败均归 vv/INT，完整 traceback 留本地，以下保留测试名与断言类别：

- `test_femvem_failed_gate_in_each_primary_run_survives_later_success`：在 `failed='np1_r1'` 子项中，W4 的 `None is not True`；notes 明确含 `solve_W4 exit timeout:`。
- `test_result_identifies_physical_check_reference`：`record["exit_code"]` 的 `1 != 0`；当前输出不足以确定该非零的根因。

box 高负载为当次采样观察，未据此认定失败根因；失败测试原有主体未由 #493 改写，也未据此认定 #493 引入回归。本轮未重试、改超时、修代码或削弱断言。按 brief，box 基线红即停止，不进入 Mac。

## Mac 与真实运行：未执行

**读码核对**：确认树 `.github/workflows/mac-highmem.yml` 的 Configure、cache guard、Build 分别从 172、183、192 行开始。Mac 应沿用其 Release/Ninja、MPI/HDF5/MFEM/JSONCONS/ECAD、依赖前缀和 linker flags，保留 tests，并构建 `sp4_step_fixtures`。本轮未执行 Mac 构建、守卫、CTest 或工作流，不声称 Mac 工具链可用。

**已解除的旧阻塞**：#493 提供 `--no-resource-retry`；依据 `lead-1213-1430.md`，12-13 17:33 与 22:56 裁定，真实运行必须携带此开关。读码确认它在真实 primary solve 超时或信号失败时立即返回，阻止缩网格重试及后续 primary/auxiliary solve，保持默认行为与门不变。本卡没有修改该实现。

**剩余执行兼容性，归 vv/INT**：该开关只覆盖真实 primary solve 的超时或信号。普通非零求解退出与读回失败仍可能继续重复；`test_no_resource_retry_preserves_runs_without_a_real_solve_resource_failure` 明确断言 real 的 `rc14` 和 `fail_readback` 路径继续后续 solve。它与本卡更宽的“首故障即停”要求尚不完全兼容。此为读码与既有测试语义，不是真实板失败实测；未改实现或断言。

**监控阻塞**：RB-0 helper 哈希与其 brief 一致，但 recorder 只采直接子进程 PGID，无法覆盖 `_measured()` 新建 session 的子进程组，也不连续采可用内存；其整条命令超时与驱动逐子进程超时口径不同。未找到首席批准的完整替代监控程序，未以 recorder 成功代替兼容性证明。

以下命令已纳入 #493 必需开关，**均未执行**。路径变量不代表已经存在的 Mac 输入与输出。允许翻译的 params 路径键限 `input`、`material_map`、`materials`，本轮没有修改任何输入。

```bash
export CHIPCAE_IMPORT_EXE="$MAC_BUILD/kernel/chipcae-import"
export CHIPCAE_PREVIEW_EXE="$MAC_BUILD/preview/chipcae-preview"
export CHIPCAE_SOLVE_EXE="$MAC_BUILD/apps/chipcae-solve/chipcae-solve"
python3 tools/vv/real_case_e2e.py thermal --params "$BOARD_PARAMS" --source-root "$SRC" --out-root "$RB1_MAC_OUT" --np 1 --repeat 2 --no-resource-retry
python3 tools/vv/real_case_e2e.py warpage --params "$BOARD_PARAMS" --source-root "$SRC" --out-root "$RB1_MAC_OUT" --np 1 --repeat 2 --no-resource-retry
python3 tools/vv/real_case_e2e.py assembly --params "$ASSEMBLY_PARAMS" --source-root "$SRC" --out-root "$RB1_MAC_OUT" --np 1 --repeat 2 --no-resource-retry
```

## 节点结论

| 节点 | 状态 | 理由 |
| --- | --- | --- |
| N3 | 无法判定 | box 合成 unit 失败且前置未闭合，thermal 未运行；无 driver 退出码、pass 行、real 数据类、C 检查、C7 或收敛证据。 |
| N10 | 无法判定 | warpage 未运行，无 verdict 或适用 W 检查；未取得链路完成证据，不声明翘曲精度达成。 |
| N18 | 无法判定 | assembly 未运行，A1–A3 未判；材料来源“示意（illustrative）”是 brief 要求口径，非本轮实测。 |
| N20 | 无法判定 | 无三份真实 run_record，无法证明各自 `missing == []` 或实测命令的 `wall_s`、`peak_rss_kib` 完整。 |

C8 **未判**：没有 np=2 明确授权、三份成功 np=1 结果、Mac MPI 或内存条件的证据。无真实记录，不伪造 `null` 字段；实际 np=1 记录中 C8 应保持 `null`，不能计为通过。所有真实 import 与 B/C 缺陷统计未判，未声称 B=0 或 C=0。

## 门与静态检查

| 设置 | 对照 |
| --- | --- |
| rtol | 未改 |
| max_iter | 未改 |
| linear / preconditioner | 未改 |
| 网格 mesh / cell_budget | 未改；拟执行命令必须关闭资源重试 |
| 材料 | 未改 |
| TIMEOUT / timeout_s | 未改，逐子进程默认超时保持原值 |
| accept_b_tier | 未改；box 两份 params 无此键 |
| --accept-b-tier / --accept | 未使用；无实际真实运行命令 |

box 输入复核与原始自身基线一致。没有 Mac 副本、源码树或返回归档，Mac status、翻译后哈希及归档传输哈希均未验证。资源仅有 box 准备采样在上限内；Mac 及真实运行无实测，无法判定。

## 偏离与处置

本轮在新 SHA 上重新建立 box 合成基线，实际失败，不挪用旧 SHA 的通过结果。按用户范围规则停止迭代，仅记录两处失败；不改既有测试、驱动或环境。P2 完整口径、P4–P6、资源监控及普通错误的首故障即停亦未闭合；Mac、真实运行和回传均未执行，不把合成失败写成真实首故障。

22:56 裁定另要求制作本地自包含执行脚本、输入包并写 status；这与本次用户明确的“不新增脚本”、唯一 README 范围及 brief 禁止写 status 冲突。依用户范围，未新增脚本、打输入包或写 status，也未将其称为就绪。用户明确 -j2 优先于 brief 的 Mac -j4 和 workflow 默认并行度；未据此改工作流或声称 Mac 已验证。

RB-1 首跑未通过验收：卡在 box 合成 unit 失败（vv/INT），另有前置与执行兼容性未闭合；这不是已发生的真实板首跑失败。

**提交前实测**：相对 origin/main 的差异仅为本 README，既有驱动、测试、CMake 与 workflow 未改；空白检查无输出。两项 prescribed 泄漏扫描均无匹配。仅改 Markdown，无 C/C++ 文件适用 clang-format。

真实板数据与全部数值只在本地记录；本次未在 Mac 上执行。
