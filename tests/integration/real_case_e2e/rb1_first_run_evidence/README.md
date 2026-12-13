# RB-1 首跑取证：前置未满足

记录日期：2026-12-13（Asia/Shanghai）。执行地点：box，仅前置核对与合成基线准备；首席选定的真实运行地点为 Mac，本次未执行 Mac 步骤。本文不构成真实板首跑通过或失败证据。

## 基线与引用

**实测**：开工 `git fetch origin` 退出 0；HEAD 与 fetched origin/main 均为完整确认 SHA `0b975188babe4a21d5004570358cca0da7b7f010`。未合并未入主线的分支，未更换确认 SHA。开工源码状态为空。

| 前置 | 结论与证据 |
| --- | --- |
| P1 HOLD 解除 | 满足证据替代条件；未声称合入。`gh pr list --head vv/vv-int-real-case-hold-release-verify --state all --json number,state,mergedAt,mergeCommit` 退出 0，输出 `[]`。该分支提交 `1ad5c3f6a9ebf3da4a60396816b91e37271723ea` 相对 origin/main 仅新增其允许的证据 README；结论原文为“HOLD 可解除。vv 比较按修订允许的基线状态逐项判定；既有失败、Skipped 和禁跑项均未计为通过。”其通过结果是引用，不计入本卡实测。 |
| P2 批准与提前告知 | **未满足**。批准依据为首席转述的 12-13 09:58 同意；未直接读取原话。`lead-1213-1430.md`，12-13 14:57 记录仍写“告知时间到时另记一行。”检索 rulings 未找到覆盖构建、四项合成测试、三条真实运行和是否包含 np=2 的已完成告知记录。 |
| P3 上游提交 | 下列三次祖先检查均退出 0。 |
| P4 输入 | box 本地输入在位，哈希基线与复核留本地；两份 params 无 `accept_b_tier` 键。未传到 Mac，尚无传输核验及翻译后基线，整体未满足。 |
| P5/P6 Mac 工具链与资源 | 无首席指定的 Mac 执行通道；未访问 Mac，未核实依赖、可用资源或竞争工作流，不算满足。 |
| P7 确认树 | 已 fetch 并冻结上述 SHA；Mac 新源码树和构建目录尚未创建。 |

**引用**：`lead-1213-1430.md`，12-13 14:57 选择 Mac 卡，box 卡留作储备、不同时跑。**实测**：box 卡既有本地记录为前置不满足、未运行；本次进程采样未发现真实运行活线。

```bash
git merge-base --is-ancestor 4c9b1aa3bed903e05b5f654538fa32188033c2b5 origin/main
git merge-base --is-ancestor 4e048294db17e0de48293ada7cc6fb550c805ff6 origin/main
git merge-base --is-ancestor 0b6f1b0e6f1fb6e3156fad42b2c338c7c52c9bf3 origin/main
```

分别对应 #477、#483、#487，退出码均为 0，无输出。

## box Release 合成基线

只复用现有驱动、测试和注册；没有新增失败测试的提交可供转绿。未新增脚本、夹具、注册或断言。使用新建的 Release/Ninja 构建目录，仅构建四项合成测试所需依赖。完整命令与原始输出留本地 `RB1-mac-record.md`、`box-configure.log`、`box-build.log`。

下面路径均为变量：`SRC` 为上述 SHA 的工作树，`BUILD` 为本卡 box 新构建目录，依赖变量指向既有安装及源码缓存。`REFERENCE_SOLVE` 与 `REFERENCE_SHA` 是既有 PieceUnion 配置所需参照，本卡不运行该项。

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

**实测**：配置与所列目标的 Release 构建均退出 0；库搜索路径及 Qt AUTOGEN 警告保留在本地配置日志。注册核对退出 0，以下仅将构建路径替换为变量，测试名与编号保留原样：

```text
Test project $BUILD
  Test #461: realcase_real_case_assembly
  Test #462: realcase_real_case_thermal
  Test #463: realcase_real_case_unit
  Test #464: realcase_real_case_warpage

Total Tests: 4
```

**实测**：本轮 box 合成 CTest 于 17:24–17:26 执行，退出 0，四项 Passed，零跳过、失败或未运行。原始输出 `box-ctest-list.log`、`box-ctest.log` 留本地；下列仅替换构建路径，时间属于合成测试，不是真实板效率数据：

```text
Test project $BUILD
    Start 461: realcase_real_case_assembly
1/4 Test #461: realcase_real_case_assembly ......   Passed   18.70 sec
    Start 462: realcase_real_case_thermal
2/4 Test #462: realcase_real_case_thermal .......   Passed    7.62 sec
    Start 463: realcase_real_case_unit
3/4 Test #463: realcase_real_case_unit ..........   Passed   74.08 sec
    Start 464: realcase_real_case_warpage
4/4 Test #464: realcase_real_case_warpage .......   Passed   13.39 sec

100% tests passed out of 4

Label Time Summary:
acceptance     = 113.79 sec*proc (4 tests)
integration    = 113.79 sec*proc (4 tests)
numerical      =  39.71 sec*proc (3 tests)
owner:INT      = 113.79 sec*proc (4 tests)
vv             = 113.79 sec*proc (4 tests)

Total Test time (real) = 113.82 sec
```

## Mac 与真实运行：未执行

**读码核对**：确认树 `.github/workflows/mac-highmem.yml` 的 Configure、cache guard、Build 分别从 172、183、192 行开始。Mac 需沿用其 Release/Ninja、MPI/HDF5/MFEM/JSONCONS/ECAD、依赖前缀及 linker flags，保留 tests，另构建 `sp4_step_fixtures`。本次未运行 Mac Configure、cache guard、Build 或 CTest，不声称 Mac 工具链可用；未派发工作流。

**读码阻塞，归 vv/INT**：`tools/vv/real_case_e2e.py` 的 `_resource_retry()` 在 real solve timeout/signal 后会减半 nx/ny；`_pipeline()` 随后仍可能继续重复或辅助步骤，与本卡不改网格、首故障即停的规则冲突。此卡仅允许 README，未修补或启动该真实运行路径。

**监控阻塞，需首席裁定**：RB-0 helper 哈希与 brief 一致，但 recorder 只监测其直接子进程的 PGID；驱动 `_measured()` 为孩子新建 session，求解进程组不在该监测范围。记录器也不连续监测可用内存，且其整条命令超时与驱动逐子进程超时的口径不同。未以 recorder 成功代替兼容性证明，未创建替代监控脚本。

下列为 brief 要求的真实运行命令，**均未执行**；路径变量不代表已经存在的 Mac 输入或输出。路径键核对限 `input`、`material_map`、`materials`，未修改输入；装配布局的 Mac 可解析性尚未验证。

```bash
export CHIPCAE_IMPORT_EXE="$MAC_BUILD/kernel/chipcae-import"
export CHIPCAE_PREVIEW_EXE="$MAC_BUILD/preview/chipcae-preview"
export CHIPCAE_SOLVE_EXE="$MAC_BUILD/apps/chipcae-solve/chipcae-solve"
python3 tools/vv/real_case_e2e.py thermal --params "$BOARD_PARAMS" --source-root "$SRC" --out-root "$RB1_MAC_OUT" --np 1 --repeat 2
python3 tools/vv/real_case_e2e.py warpage --params "$BOARD_PARAMS" --source-root "$SRC" --out-root "$RB1_MAC_OUT" --np 1 --repeat 2
python3 tools/vv/real_case_e2e.py assembly --params "$ASSEMBLY_PARAMS" --source-root "$SRC" --out-root "$RB1_MAC_OUT" --np 1 --repeat 2
```

## 节点结论

| 节点 | 状态 | 理由 |
| --- | --- | --- |
| N3 | 无法判定 | 前置未满足，thermal 未运行；无 driver 退出码、pass 行、C 检查或收敛证据。 |
| N10 | 无法判定 | warpage 未运行；无链路完成证据，不声明翘曲精度达成。 |
| N18 | 无法判定 | assembly 未运行，A1–A3 未判；材料来源“示意（illustrative）”是 brief 要求的标注口径，非本轮实测。 |
| N20 | 无法判定 | 无三份真实 run_record，不能证明各自 `missing == []` 或实测命令的 `wall_s`、`peak_rss_kib` 完整。 |

C8 **未判**：未找到 np=2 的明确授权，且三份 np=1 结果、Mac MPI 与内存条件均未验证；未运行可选阶段。没有生成真实记录，不伪造 `null` 字段；按 brief，只有 np=1 的记录中 C8 应保持 `null`，不能计为通过。B/C 缺陷统计同样未判，未声称 B=0 或 C=0。

## 门与静态检查

| 设置 | 对照 |
| --- | --- |
| rtol | 未改 |
| max_iter | 未改 |
| linear / preconditioner | 未改 |
| 网格 mesh / cell_budget | 未改；真实路径的自动重试冲突尚未解除 |
| 材料 | 未改 |
| TIMEOUT / timeout_s | 未改 |
| accept_b_tier | 未改；box 两份 params 无此键 |
| --accept-b-tier / --accept | 未使用；无实际真实运行命令 |

box 输入复核与其自身基线一致。没有 Mac 副本、源码树或返回归档，因此 Mac status、翻译后哈希与传输归档哈希均未验证。资源只可报告 box 准备采样在上限内；Mac 及真实运行资源结果无实测，无法判定。

## 偏离与处置

由于 P2 和 Mac 通道缺失，完成 box 准备后停止，未执行计划的 Mac、真实运行及回传步骤。驱动与记录器兼容性需范围外处理或首席裁定，本卡不改工具或测试。用户本次明确的 -j2 优先于 brief 的 Mac -j4 和 workflow 的默认并行度；Mac 尚未执行，不声称已按该并行度验证。

RB-1 首跑未通过验收：卡在前置未满足（告知与通道）及执行兼容性阻塞（vv/INT）；这不是已发生的真实板首跑失败。

**提交前实测**：相对 origin/main 仅新增本 README，现有源码、测试及注册未改；`git diff --cached --check` 无输出。按 brief 的本地模式文件扫描及路径扫描均无匹配（grep 退出 1），未将真实板数据入库。

真实板数据与全部数值只在本地记录；本次未在 Mac 上执行。
