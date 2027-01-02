# 合成装配 E2E HOLD 解除证据（2026-12-14 审查修正，保留 12-13 实测）

HOLD 保持，原因：A→H 包含 P1 之外的上游提交，不满足验收第 10 条「差别只有 P1」的比较范围，现有证据不足以解除 HOLD。既有失败、Skipped 和禁跑项均未计为通过。

本次审查修正撤回先前解除判定；下文 2026-12-13 的构建、运行、映射表和归档仍按原提交与原状态保留，不能替代符合提交范围的比较。[U-20261213-052] 仅调整真实板 kind 的测试排除范围，没有放宽 A/H 的提交范围要求。

**2026-12-13 实测**：Git 查询、两套干净 Release 构建、CTest、装配归档与 jacobi 对照。**读码结论**：门和历史材料语义对照。**引用**：上轮首次 M3 失败及 brief 历史数字，不计入本轮通过数。真实板未验证。Mac 未验证。

本 README 续接已提交的 a057daa64f953f628956cf12da8943c730e3b40a：先前实施已在下述新建干净 A/H 树完成 Release 构建、独立验收和 jacobi 对照；本次开工 fetch 后 origin/main 仍为同一 H，只补跑修订 [U-20261213-052] 允许的 vv 比较。两源码树仍干净、完整 SHA 和两份有效 cache 的 SHA256 与归档一致，故续用已有构建，未重复创建树或重跑已通过的独立验收。

本次实测/重新校验：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/preflight.json`、`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/environment.json`；原三轮各 94 个文件的大小和 SHA256 全部复核，重新计算 digest、HDF5 材料和零位移并交叉核对 solver/FVM_LINEAR 事件：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/archive-inventory-revalidated.json`、`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/prior-acceptance-revalidated.json`。静态门/六历史材料与完整 Git diff 复核：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/static-revalidated.json`、`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/diff-gates-revalidated.json`。helper 按当前文件刷新；两侧运行环境逐项相同（仅证据队列与 TMPDIR 各自独立），未另调配置、求解参数或门。环境对照：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/execution-environment-comparison.json`。

历史最终复核（2026-12-13 17:32 +08:00）：本次从 1ad5c3f6a9ebf3da4a60396816b91e37271723ea 续跑，开工 `git fetch origin` exit 0，origin/main 仍为下表 H；重新查询远端、核对 P1/P2/M3 祖先、A=P1 第一父提交、两源码树干净和 Release cache 与原归档逐字相同。刷新 helper 后通过普通 `ctest` 执行 6 次 **仅注册查询**：A/B 全量与排除后 vv 清单各一次，另查 realcase/M3；仍分别为 40→38、2、4 项。所有 CTest 均解析到 `/workspace/tasks/shim/ctest`，查询前可用内存大于 4 GiB、load1 小于 6。此次没有重新配置、构建或执行测试；下文运行时间、RSS 与收敛数字仍归属于此前实测。

```bash
python3 -B /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/final-audit-20261213T093000Z/audit.py
```

该复核 exit 0。命令、退出码、注册原文、当前可执行文件哈希与依赖检查：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/final-audit-20261213T093000Z/commands.json`、同目录 `audit-result.json`。逐一重核三轮共 282 个归档文件的大小与 SHA256，再从 HDF5/events 重算 digest、材料、零位移及 PC/迭代/残差；结果与原分析一致，详见同目录 `acceptance-revalidated.json`。原始 JUnit 与 CTest 文本逐项交叉核对：独立 unit 209 项、assembly 三轮与 M3 四项均保留 Passed；标签 A=34 Passed/2 Failed/2 Skipped，B=35 Passed/1 Failed/2 Skipped，原 exit 8 保留，无缺失、新增非 Passed 或 Passed 退化。既有 field_compare 失败输出在只统一源码树前缀后相同，未重试、未计通过。静态材料六例、完整 diff 与 34 条敏感行也复核一致，详见同目录 `static-revalidated.json`、`diff-full.stdout.log`、`sensitive-diff.stdout.log`。

复核工具偏差：外部解析器最初要求点线后有空格，漏读 CTest 的 `...***Failed`/`...***Skipped` 格式，导致核验脚本 exit 1；修正后从同一原始日志解析完整 38 项，exit 0。错误与最小复现保存在同目录 `instrumentation-correction.json`、`audit-initial.py`；这是仓库外解析修复，没有重新执行验收或改变失败/跳过状态。先前证据与首次求解失败原文均保留。

## 基线与提交 SHA

| 对象 | 完整 SHA | 父提交 |
| --- | --- | --- |
| 开工提交树 | c33bd41d0741da694d416cd2323f039be2279f41 | c0fd55a692a1363b923ab2db3c49baee7ee4a110 0b975188babe4a21d5004570358cca0da7b7f010 |
| 本次续验开工提交树 | a057daa64f953f628956cf12da8943c730e3b40a | c33bd41d0741da694d416cd2323f039be2279f41 |
| 最终复核开工提交树 | 1ad5c3f6a9ebf3da4a60396816b91e37271723ea | a057daa64f953f628956cf12da8943c730e3b40a |
| M/H：开工 fetched origin/main | 0b975188babe4a21d5004570358cca0da7b7f010 | 69126cddef76028d0d871a3eaf13804dd80cd2da |
| A：P1 第一父提交 | 3785413d42c53e312fdd984d6f38952a2bf049f2 | d35818f3bebf480c7f1ead935efdd7b24927df49 |
| P1：assembly-e2e-unblock / #483 | 4e048294db17e0de48293ada7cc6fb550c805ff6 | 3785413d42c53e312fdd984d6f38952a2bf049f2 |
| P2：footprint.box / #477 | 4c9b1aa3bed903e05b5f654538fa32188033c2b5 | e87e415428ad830c06834bb62a4a618ee57a5963 |

`git fetch origin` exit 0；P1/P2 及 M3 #425（168d6eb73dfc63c88a708ddcbbad5322d1da2474）、#434（03dbe5f6f02628c7f463b46b566dc3b9319fa3ee）均为 H ancestor，exit 0。前置满足；不另声称 ci-ok 状态。原始命令/输出/退出码：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/preflight.json`、`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/ancestry.json`。

旧 expected-materials head=2bf7c38d6aefecdc14c5d267a48f7590db10288e，dup-material head=fcef228d8e06cd1b6341b7a77b93e7bf4dfb0b32；远端仍存在，按修订不合入确认树。默认 AMG 卡已退役，驱动保持默认 jacobi；P1 仅令 assembly 夹具显式 gamg。

历史新 worktree：A=`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/baseline`，H=`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/confirmation`。普通 detached 检出，无手工 merge/cherry-pick/补丁，无冲突。验收同时要求 M=H、A=P1 第一父提交且 A/H 只差 P1。实际 A→H 共 11 个提交，除 P1 外还有 10 个上游提交（#482、#484–#492），因此提交范围不符合，不能据此解除 HOLD；仅声明「不作单因素归因」不足以满足该条件。

2026-12-14 Git 范围实测（原始输出与完整额外提交列表：`/workspace/tasks/logs/vv-int-real-case-hold-release-verify-review-20261214/scope.json`）：

```bash
git rev-parse 4e048294db17e0de48293ada7cc6fb550c805ff6^1
# 3785413d42c53e312fdd984d6f38952a2bf049f2
git rev-list --count 3785413d42c53e312fdd984d6f38952a2bf049f2..0b975188babe4a21d5004570358cca0da7b7f010
# 11
git rev-list --count 4e048294db17e0de48293ada7cc6fb550c805ff6..0b975188babe4a21d5004570358cca0da7b7f010
# 10
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2...4e048294db17e0de48293ada7cc6fb550c805ff6 --stat
```

仅 P1 的静态差异为：

```text
 .../real_case_e2e/test_real_case_assembly.py       |   3 +
 .../real_case_e2e/test_real_case_unit.py           | 137 +++++++++++++++++++++
 tools/vv/real_case_e2e.py                          |   5 +-
 3 files changed, 144 insertions(+), 1 deletion(-)
```

它与下文 A...H 的 20 文件差异不同。该静态核对没有提供 A/P1 配对实跑，不能把它与 H 的运行结果拼接为符合范围的验收。A 已由验收固定，H 又要求取开工时 main；现有记录无法同时满足「只差 P1」。在比较口径得到协调并补齐相应实跑证据前，保持 HOLD；不擅自把 H 改称 P1、不移动 A，也不在确认树反向补丁删去其它提交。

## 完整命令与配置

外部脚本均留在 `/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence`，不入库。`configure.sh` 对两树使用相同选项、编译器、依赖和环境；完整原文如下（变量分别为 A/H 源树与独立构建目录）：

```bash
cmake -S "$source_dir" -B "$build_dir" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_BUILD_TESTS=ON \
  -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ENABLE_HDF5=ON \
  -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_OCCT=ON \
  -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON \
  -DCHIPCAE_ENABLE_MFEM=ON -DMFEM_DIR=/workspace/deps-petsc-3.24.3/mfem/lib/cmake/mfem \
  -DCHIPCAE_ENABLE_MPI=ON -DMPI_C_COMPILER=/workspace/tools/env/bin/mpicc \
  -DMPI_CXX_COMPILER=/workspace/tools/env/bin/mpicxx \
  -DMPIEXEC_EXECUTABLE=/workspace/tools/env/bin/mpiexec \
  -DPython3_EXECUTABLE=/workspace/tools/env/bin/python3.12 \
  '-DCMAKE_PREFIX_PATH=/workspace/deps/jsoncons;/workspace/deps/istepcli-occt76/usr;/workspace/deps/ctecontract-hdf5;/workspace/tools/env' \
  -DFETCHCONTENT_SOURCE_DIR_CLIPPER2=/workspace/tasks/build-solve-fvm-default-amg-tsirm-petsc324-tdd-release/_deps/clipper2-src \
  -DFETCHCONTENT_SOURCE_DIR_EXPAT=/workspace/tasks/build-solve-fvm-default-amg-tsirm-petsc324-tdd-release/_deps/expat-src \
  -DFETCHCONTENT_SOURCE_DIR_MINIZ=/workspace/tasks/build-solve-fvm-default-amg-tsirm-petsc324-tdd-release/_deps/miniz-src \
  -DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE=/workspace/tasks/build-solve-fvm-default-amg-tsirm-petsc324-tdd-release/apps/chipcae-solve/chipcae-solve \
  -DCHIPCAE_REGION_UNION_COMPARISON_BASE=520c9b5b23c6dd642634f0fde40a17d0d2b40831 \
  -DFETCHCONTENT_SOURCE_DIR_YAML-CPP=/workspace/tasks/build-solve-fvm-default-amg-tsirm-petsc324-tdd-release/_deps/yaml-cpp-src
```

```bash
RUN=/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z
E="$RUN/evidence"
git fetch origin
git worktree add --detach "$RUN/baseline" 3785413d42c53e312fdd984d6f38952a2bf049f2
git worktree add --detach "$RUN/confirmation" 0b975188babe4a21d5004570358cca0da7b7f010
bash "$E/configure.sh" "$RUN/confirmation" "$RUN/build-confirmation"
bash "$E/configure.sh" "$RUN/baseline" "$RUN/build-baseline"
```

```bash
eval "$(/workspace/tasks/full-ctest-env.sh "$build_dir" /workspace/briefs/vv-int-real-case-hold-release-verify.md)"
export PATH=/workspace/tasks/shim:$PATH
export LD_LIBRARY_PATH=/workspace/deps-petsc-3.24.3/petsc/lib:${LD_LIBRARY_PATH:-}
cmake --build "$build_dir" -j2
cmake --build "$build_dir" --target sp4_step_fixtures -j2
```

helper 在 configure 前、configure 后、build/test 前执行，始终将 shim 恢复到 PATH 首位。启动前检查 `free -g`/load；每次等待 MemAvailable≥4 GiB 且 load1≤6，读数在各 launch/configure 日志。构建期间 load 升高时不终止已启动命令。所有构建/CTest 使用普通工具名，经共享 slot 排队。

首次配置使用现成 PieceUnion 参照满足强制注册项；两树构建后，将两套配置统一指向本轮 A 的 solver 和真实 SHA，未改源码或测试门。此参照仅用于未被本轮选择的 PieceUnion 测试。命令原文：

```bash
#!/bin/bash
set -euo pipefail
E=$(dirname "$0")
RUN=$(dirname "$E")
for kind in baseline confirmation; do
 build_dir="$RUN/build-$kind"
 eval "$(/workspace/tasks/full-ctest-env.sh "$build_dir" /workspace/briefs/vv-int-real-case-hold-release-verify.md)"
 export PATH=/workspace/tasks/shim:$PATH
 python3 "$E/wait-resources.py"
 cmake -S "$RUN/$kind" -B "$build_dir" -DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE="$RUN/build-baseline/apps/chipcae-solve/chipcae-solve" -DCHIPCAE_REGION_UNION_COMPARISON_BASE=3785413d42c53e312fdd984d6f38952a2bf049f2
 eval "$(/workspace/tasks/full-ctest-env.sh "$build_dir" /workspace/briefs/vv-int-real-case-hold-release-verify.md)"
 export PATH=/workspace/tasks/shim:$PATH
done
```

该配置刷新输出/退出码：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/finalize-reference.log`、`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/finalize-reference-exit.json`。两树 configure/build/fixture target 实际 exit 见 `/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/configure-build-baseline-exit.json` 和 `/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/configure-build-confirmation-exit.json`，原文分别为同目录 `configure-build-baseline.log` / `configure-build-confirmation.log`。

| 项目 | A/H 有效配置 |
| --- | --- |
| 构建/编译器 | Release；/usr/bin/cc / /usr/bin/c++；launcher=ccache |
| tests / HDF5 / MFEM / ECAD / MPI / OCCT / JSONCONS | 全部 ON |
| PETSc | MFEM_USE_PETSC=ON；PETSc 3.24.3（独立 CHIPCAE_ENABLE_PETSC/HYPRE 开关 OFF 不代表 MFEM 未链接 PETSc） |
| MFEM_DIR | /workspace/deps-petsc-3.24.3/mfem/lib/cmake/mfem |
| 依赖前缀 | /workspace/deps/jsoncons;/workspace/deps/istepcli-occt76/usr;/workspace/deps/ctecontract-hdf5;/workspace/tools/env |
| MPI launcher | /workspace/tools/env/bin/mpiexec；Open MPI 5.0.11 |
| Python | {"executable": "/workspace/tools/env/bin/python3.12", "numpy": "2.5.5", "h5py": "3.16.0"} |
| 工具解析 | cmake / ctest / ninja → /workspace/tasks/shim/ 同名包装器 |

`chipcae-solve`、`chipcae-import`、`chipcae-preview`、`sp4_step_fixtures` 两树全存在，ldd 无缺库；有效 cache、工具路径、Python/MPI 以及环境原文：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/environment.json`；父 PETSc/FVM/LD_PRELOAD 选项为空，见 parent-petsc-env.json；逐项配置等同性：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/configuration-comparison.json`。

## 注册、测试与资源实测

计时环境偏差：首次外部包装器因 /usr/bin/time 不存在而 exit 1，CTest 尚未启动；原错误留在 `/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/instrumentation-initial-registration/output.log`，包装器退出码留在 instrumentation-initial-exit.json。改用仓库外 time-resource.py 的 os.wait4 ru_maxrss（Linux KiB，waited 进程树最大值，不相加），并先完成 16 MiB 分配预检：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/timer-probe.json`。这是启动仪器修复，不是重跑失败验收；未改测试、求解参数或门。

原始输出（exit 0）：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/registration-realcase/output.log`。

```text
Test project /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation
  Test #461: realcase_real_case_assembly
  Test #463: realcase_real_case_unit

Total Tests: 2
```

原始输出（exit 0）：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/registration-m3/output.log`。

```text
Test project /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation
  Test  #50: solve_fvm_thermal
  Test  #55: solve_fvm_elastic
  Test #307: solve_fvm_default_amg
  Test #405: fvm_fvm_case_e2e

Total Tests: 4
```

解析确认指定 realcase 恰 2 项、M3 恰 4 项；`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/registration-validation.json`。每次 assembly 使用独立 TMPDIR。所有运行保存 command.json、output.log、LastTest.log、results.xml、metrics.json、time.txt；它们的绝对目录如下：

- `/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/unit`。
- `/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/assembly-1`。
- `/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/assembly-2`。
- `/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/assembly-3`。
- `/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/m3`。

完整逐文件绝对路径索引：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/evidence-index.json`。

实际 argv（JUnit 选项只保存结果，不改变断言）：

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation -N -R '^(realcase_real_case_unit|realcase_real_case_assembly)$'
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation -R '^realcase_real_case_unit$' --output-on-failure -j1 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/unit/results.xml
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation -R '^realcase_real_case_assembly$' --output-on-failure -j1 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/assembly-1/results.xml
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation -R '^realcase_real_case_assembly$' --output-on-failure -j1 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/assembly-2/results.xml
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation -R '^realcase_real_case_assembly$' --output-on-failure -j1 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/assembly-3/results.xml
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation -N -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$'
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$' --output-on-failure -j1 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/m3/results.xml
```

| 运行 | 状态 | exit | CTest 总墙钟 s | 包装墙钟 s | 采样单进程峰值 MiB | wait4 最大 RSS MiB |
| --- | --- | --- | --- | --- | --- | --- |
| unit | realcase_real_case_unit: Passed | 0 | 74.71 | 74.794774 | 83.004 | 83.004 |
| assembly-1 | realcase_real_case_assembly: Passed | 0 | 22.31 | 22.487817 | 217.340 | 219.449 |
| assembly-2 | realcase_real_case_assembly: Passed | 0 | 18.34 | 18.415722 | 217.617 | 219.695 |
| assembly-3 | realcase_real_case_assembly: Passed | 0 | 18.24 | 18.319630 | 218.895 | 219.520 |
| m3 | solve_fvm_thermal: Passed, solve_fvm_elastic: Passed, solve_fvm_default_amg: Passed, fvm_fvm_case_e2e: Passed | 0 | 468.48 | 468.546169 | 1110.977 | 1111.148 |

unit 内部实际 209 项，LastTest.log 为 OK，内部 skip 检查=[]。三次 assembly 的 Passed/非 Skipped 及无 SKIP/NEEDS-ATTENTION 由归档分析核验。20 ms 名义间隔监测各后代，任一超过 4096 MiB 即终止，本轮超限标记见 metrics.json；采样可能漏掉短命进程峰值，另保留外部 wait4 和 driver wait4 数据。包装墙钟包含 slot 等待，不与纯测试时间混用。

### 保留首次失败与上游修复

引用上轮首次失败（H=362431cb118a2eae8a67a5b41e8596e703a59c2b）：M3 solve_fvm_default_amg 首个 TSIRM 子例 ksp-selected-jacobi-np1，solver exit=1，PETSc 报 `Internal error, solver returned without setting converged reason`，CTest 组 exit 8。原始证据已归档到 `/workspace/tasks/logs/archive/hold-release-verify-0727/evidence/m3/LastTest.log` 和 `output.log`；未删除或改写。

本轮 H 已含 #492（0b975188babe4a21d5004570358cca0da7b7f010），处理 runtime TSIRM 内层选项并加强观测断言；这次为修复后的新树验证，不是同树重试掩盖失败。原始改动：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/tsirm-fix.log`。本轮 M3 实际状态以上表为准。

## 归档与收敛实测

先完成外部观察器预检：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/capture-probe/result.json`。外部 sitecustomize 只在 TemporaryDirectory cleanup 时通知独立 observer 并等待复制完成，再执行原 cleanup；不改仓库测试/断言/求解参数。每次核对输入哈希、重算三个 digest、验证 case/stack/solver logs/HDF5 完整性，FVM_LINEAR 与 solver 事件的 iterations/residual 精确交叉核对。清单：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/archive-inventory.json`；分析：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/acceptance-analysis.json`。

- 完成记录：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/assembly-1/archive/chipcae-realcase-e2e-wc99zfka/outputs/20261213_0b97518/assembly/run_record.json`。
- 完成记录：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/assembly-2/archive/chipcae-realcase-e2e-e6qe50e3/outputs/20261213_0b97518/assembly/run_record.json`。
- 完成记录：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/assembly-3/archive/chipcae-realcase-e2e-e_omhgp8/outputs/20261213_0b97518/assembly/run_record.json`。

| 运行 | stack SHA256 | layers / regions | expected / HDF5 present | welded / cut |
| --- | --- | --- | --- | --- |
| assembly-1 | 5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7 | 5 / 6 | ['copper'] / ['copper', 'fr4_eq'] | 1 / 0 |
| assembly-2 | 5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7 | 5 / 6 | ['copper'] / ['copper', 'fr4_eq'] | 1 / 0 |
| assembly-3 | 5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7 | 5 / 6 | ['copper'] / ['copper', 'fr4_eq'] | 1 / 0 |

每轮归档 94 个文件，实际网格 10432 hex / 0 cut。每轮 verdict=pass；C1–C10、A1–A3、适用 W1/W2/W4 严格为 True；np1_r1/r2 digest 逐字一致，np2_r1 存在；原 C8=1e-8。lid/stiffener、footprint.box 无 polygon、双材料成员、零 cut cells、整数 welded-interface 与 W4 零位移断言均原样执行。mesh 输入 4×4、levels=0 未改；实际网格见 record.mesh。保留 `set(expected) <= present`，并另验 `{copper,fr4_eq} <= present`，没有回填期望集合。

| 轮次 | np1_r1 digest | np1_r2 digest | np2_r1 digest |
| --- | --- | --- | --- |
| assembly-1 | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | d4bcb22c183e8f1f41b5deb1a7ae9a9131cb08d3e2b203cae1ac4e9b9fccbca7 |
| assembly-2 | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | d4bcb22c183e8f1f41b5deb1a7ae9a9131cb08d3e2b203cae1ac4e9b9fccbca7 |
| assembly-3 | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | d4bcb22c183e8f1f41b5deb1a7ae9a9131cb08d3e2b203cae1ac4e9b9fccbca7 |

| 轮次 | 运行/重复 | 场 | 实际 PC | iterations | final_residual（solver event） | fallback 数 |
| --- | --- | --- | --- | --- | --- | --- |
| assembly-1 | auxiliary/W4/np1_r1 | thermal | hypre | 0 | 0 | 0 |
| assembly-1 | auxiliary/W4/np1_r1 | elastic | gamg | 0 | 0 | 0 |
| assembly-1 | np1_r1 | thermal | hypre | 15 | 7.177361605745808e-13 | 0 |
| assembly-1 | np1_r1 | elastic | gamg | 89 | 6.151935073135305e-12 | 0 |
| assembly-1 | np1_r2 | thermal | hypre | 15 | 7.177361605745808e-13 | 0 |
| assembly-1 | np1_r2 | elastic | gamg | 89 | 6.151935073135305e-12 | 0 |
| assembly-1 | np2_r1 | thermal | hypre | 16 | 4.0844024414772485e-13 | 0 |
| assembly-1 | np2_r1 | elastic | gamg | 90 | 6.412820922089788e-12 | 0 |
| assembly-2 | auxiliary/W4/np1_r1 | thermal | hypre | 0 | 0 | 0 |
| assembly-2 | auxiliary/W4/np1_r1 | elastic | gamg | 0 | 0 | 0 |
| assembly-2 | np1_r1 | thermal | hypre | 15 | 7.177361605745808e-13 | 0 |
| assembly-2 | np1_r1 | elastic | gamg | 89 | 6.151935073135305e-12 | 0 |
| assembly-2 | np1_r2 | thermal | hypre | 15 | 7.177361605745808e-13 | 0 |
| assembly-2 | np1_r2 | elastic | gamg | 89 | 6.151935073135305e-12 | 0 |
| assembly-2 | np2_r1 | thermal | hypre | 16 | 4.0844024414772485e-13 | 0 |
| assembly-2 | np2_r1 | elastic | gamg | 90 | 6.412820922089788e-12 | 0 |
| assembly-3 | auxiliary/W4/np1_r1 | thermal | hypre | 0 | 0 | 0 |
| assembly-3 | auxiliary/W4/np1_r1 | elastic | gamg | 0 | 0 | 0 |
| assembly-3 | np1_r1 | thermal | hypre | 15 | 7.177361605745808e-13 | 0 |
| assembly-3 | np1_r1 | elastic | gamg | 89 | 6.151935073135305e-12 | 0 |
| assembly-3 | np1_r2 | thermal | hypre | 15 | 7.177361605745808e-13 | 0 |
| assembly-3 | np1_r2 | elastic | gamg | 89 | 6.151935073135305e-12 | 0 |
| assembly-3 | np2_r1 | thermal | hypre | 16 | 4.0844024414772485e-13 | 0 |
| assembly-3 | np2_r1 | elastic | gamg | 90 | 6.412820922089788e-12 | 0 |

表中实际 PC 来自 FVM_LINEAR；record.solver.preconditioner 只是请求值。不把 M3 的迭代上限用于 assembly 新门。完整逐运行事件与 driver 子进程 RSS 在 acceptance-analysis.json。

### jacobi 并列对照

仅在仓库外草稿删除 assembly_params 的 linear 键，使其回到驱动默认 jacobi；其它输入、断言、网格与环境保留。差异：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/jacobi-draft.diff`。实际命令/输出/资源/记录：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/jacobi`；分析：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/jacobi-analysis.json`。非收敛格使用 stderr true_residual，成功格使用 solver event final_residual，未混用。

| 对照 | 运行/重复 | 场 | PC 证据 | iterations | 残差及口径 | KSP reason/状态 |
| --- | --- | --- | --- | --- | --- | --- |
| AMG assembly-1 | np1_r1 | thermal | hypre（FVM_LINEAR） | 15 | 7.177361605745808e-13（solver event） | 成功事件 |
| AMG assembly-1 | np1_r1 | elastic | gamg（FVM_LINEAR） | 89 | 6.151935073135305e-12（solver event） | 成功事件 |
| AMG assembly-1 | np1_r2 | thermal | hypre（FVM_LINEAR） | 15 | 7.177361605745808e-13（solver event） | 成功事件 |
| AMG assembly-1 | np1_r2 | elastic | gamg（FVM_LINEAR） | 89 | 6.151935073135305e-12（solver event） | 成功事件 |
| AMG assembly-1 | np2_r1 | thermal | hypre（FVM_LINEAR） | 16 | 4.0844024414772485e-13（solver event） | 成功事件 |
| AMG assembly-1 | np2_r1 | elastic | gamg（FVM_LINEAR） | 90 | 6.412820922089788e-12（solver event） | 成功事件 |
| jacobi 草稿 | np1_r1 | thermal | 请求 jacobi；失败路径未发实际 PC 事件 | 500 | 3.4215820264494812e-06（stderr true_residual） | -3 |
| jacobi 草稿 | np1_r2 | thermal | 请求 jacobi；失败路径未发实际 PC 事件 | 500 | 3.4215820264494812e-06（stderr true_residual） | -3 |
| jacobi 草稿 | np2_r1 | thermal | 请求 jacobi；失败路径未发实际 PC 事件 | 500 | 3.421586974122449e-06（stderr true_residual） | -3 |
| jacobi 草稿 | 所有主运行 | elastic | 未执行 | 未测 | 未测 | 热场失败后未进入力场 |

driver 保留既有执行顺序：主运行三项各失败后仍完成其它既定 np/重复和 W4 辅助检查；没有额外重试。W4 辅助零右端另有 thermal/elastic 的 jacobi、0 步/0 残差事件，不当作主运行力场成功。

```json
{
  "record_path": "/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/jacobi/archive/chipcae-realcase-e2e-dh2fuiwv/outputs/20261213_0b97518/assembly/run_record.json",
  "record_verdict": "fail",
  "driver_exit_code": 1,
  "process_exit_code": 1,
  "requested_linear": {
    "preconditioner": "jacobi",
    "rtol": 1e-12
  },
  "requested_pc_evidence": "case.json; code-reading request, not an observed FVM_LINEAR PC",
  "failures": [
    {
      "log": "/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/jacobi/archive/chipcae-realcase-e2e-dh2fuiwv/outputs/20261213_0b97518/assembly/logs/solve_np2_r1.stderr.log",
      "full_line": "chipcae-solve: fvm/thermal: INTERNAL: SOLVER_NOT_CONVERGED (KSP nonconvergence) field=T reason=-3 iterations=500 true_residual=3.4215869741224492e-06 rtol=9.9999999999999998e-13 norm_type=unpreconditioned",
      "field": "T",
      "reason": -3,
      "iterations": 500,
      "true_residual": 3.421586974122449e-06,
      "residual_source": "stderr true_residual"
    },
    {
      "log": "/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/jacobi/archive/chipcae-realcase-e2e-dh2fuiwv/outputs/20261213_0b97518/assembly/logs/solve_np1_r1.stderr.log",
      "full_line": "chipcae-solve: fvm/thermal: INTERNAL: SOLVER_NOT_CONVERGED (KSP nonconvergence) field=T reason=-3 iterations=500 true_residual=3.4215820264494812e-06 rtol=9.9999999999999998e-13 norm_type=unpreconditioned",
      "field": "T",
      "reason": -3,
      "iterations": 500,
      "true_residual": 3.4215820264494812e-06,
      "residual_source": "stderr true_residual"
    },
    {
      "log": "/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/jacobi/archive/chipcae-realcase-e2e-dh2fuiwv/outputs/20261213_0b97518/assembly/logs/solve_np1_r2.stderr.log",
      "full_line": "chipcae-solve: fvm/thermal: INTERNAL: SOLVER_NOT_CONVERGED (KSP nonconvergence) field=T reason=-3 iterations=500 true_residual=3.4215820264494812e-06 rtol=9.9999999999999998e-13 norm_type=unpreconditioned",
      "field": "T",
      "reason": -3,
      "iterations": 500,
      "true_residual": 3.4215820264494812e-06,
      "residual_source": "stderr true_residual"
    }
  ],
  "actual_pc_events": [
    {
      "run": "/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/jacobi/archive/chipcae-realcase-e2e-dh2fuiwv/outputs/20261213_0b97518/assembly/auxiliary/W4/np1_r1",
      "event": {
        "field": "thermal",
        "pc": "jacobi",
        "its": 0,
        "residual": 0
      }
    },
    {
      "run": "/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/jacobi/archive/chipcae-realcase-e2e-dh2fuiwv/outputs/20261213_0b97518/assembly/auxiliary/W4/np1_r1",
      "event": {
        "field": "elastic",
        "pc": "jacobi",
        "its": 0,
        "residual": 0
      }
    }
  ],
  "fallback_events": [],
  "wall_seconds": 10.50570499999958,
  "sampled_max_rss_MiB": 213.96875,
  "rss_limit_exceeded": false,
  "primary_elastic_result": "主运行 np1_r1/np1_r2/np2_r1 的热场均失败，主运行力场未执行；W4 辅助零右端热/力场另有 0 步/0 残差事件，不混作主运行成功。"
}
```

brief 12-12 jacobi 探针热场 500 步、reason=-3、true_residual=2.2658280299781706e-05；更早 783/1044 步属于历史引用，未复测到对应完整热/力链，不当成本轮实测或新门。

## 门与材料语义（读码结论）

```bash
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2...0b975188babe4a21d5004570358cca0da7b7f010 --stat
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2...0b975188babe4a21d5004570358cca0da7b7f010 | rg -n '^[-+].*(rtol|max_iter|PARALLEL_RTOL|energy_imbalance|synthetic_noncut_warpage_rtol|TIMEOUT|SKIP|xfail)'
```

完整 diff/stat、命令与 exit：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/diff-full.log`、`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/diff-stat.log`、`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/diff-commands.json`。M...H 的空 diff 也保留在 diff-m-h.log；下列门核对实际使用 A...H，包含额外上游改动，仅保留为历史观察，不作为「只差 P1」的验收证据。

```text
.github/workflows/ci.yml                           |    8 +-
 .github/workflows/mac-pr482-coarse-lu.yml          |  190 ++++
 apps/chipcae-solve/src/main.cpp                    |   18 +-
 mesh/background/src/tensor_grid.cpp                |    3 +-
 solvers/fem/src/product_thermoelastic.cpp          |  244 +++--
 .../tests/product_pmg_colagg_evidence/README.md    | 1119 ++++++++++++++++++++
 solvers/fvm/src/thermal.cpp                        |   14 +
 tests/integration/fvm_case_e2e/fvm_case_util.py    |   49 +-
 .../integration/fvm_case_e2e/test_fvm_case_e2e.py  |   41 +
 tests/integration/mesh_p1/thickness_levels.cpp     |    2 +-
 tests/integration/real_case_e2e/README.md          |   60 ++
 .../real_case_e2e/test_real_case_assembly.py       |    3 +
 .../real_case_e2e/test_real_case_unit.py           | 1008 +++++++++++++++++-
 tests/solve/CMakeLists.txt                         |    6 +
 tests/solve/product/test_product_cli.py            |   52 +-
 tests/solve/product/test_thermoelastic.cpp         |  179 +++-
 tests/solve/test_fvm_default_amg.py                |    7 +
 tests/solve/test_np2_rerun_rank_exit.py            |  133 +++
 .../region_ls/test_plan_axes_ceil_roundoff.cpp     |   76 ++
 tools/vv/real_case_e2e.py                          |  211 +++-
 20 files changed, 3288 insertions(+), 135 deletions(-)
```

| 门 | A/H 对照 |
| --- | --- |
| assembly linear | P1 新增 gamg；rtol=1e-12 未改；max_iter 仍省略，thermal.hpp 默认 500 未改 |
| 热场残差守卫 | thermal.cpp:453、:536 保留有限真残差 <= configured_rtol*bnorm；:586 非收敛报错；仅增加 TSIRM 内层选项处理 |
| 力场残差守卫 | elastic.cpp 逐字未改 |
| 重复/C8 | digest 全等断言逐字未改；_parallel_check AST 未改；PARALLEL_RTOL=1e-8 |
| A2 | _material_membership AST 未改，set(expected)<=present；assembly 另要求 copper/fr4_eq |
| 能量/warpage | _check_c4/_check_c9 AST 未改；energy_imbalance=1e-9、synthetic_noncut_warpage_rtol=.05 |
| CTest/assembly assertions | realcase CMakeLists 与 inspect_assembly AST 未改；TIMEOUT 1800、SKIP_RETURN_CODE 77 未改 |
| M3 迭代门 | thermal hypre 50/其它 250；elastic 250、l_shape 500 未改；#492 只新增内层 rtol=1e-14 的 ASCII 输出观测断言 |

thermal.cpp 不能声称整文件未改；移除唯一新增 TSIRM 块后与 A 逐字相同。M3 测试移除唯一新增的 7 行观测断言后与 A 逐字相同。证据：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/gate-semantics.json`、`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/static-results.json`。

敏感筛选原文（34 行），每行解释如下；较宽的筛选包含不用于 assembly 的 FEM/VEM 文档/单元参数和新测试的 TIMEOUT，均如实披露：

```text
1037:+`solver.linear.rtol` and `max_iter` are not read by this mechanics path.
1628:+| Propagate caller stopping settings or reject unsupported settings | The brief explicitly requires component-owned 1e-12 / 1000 stopping constants, forbids changing the component, and excludes reading case `solver.linear.rtol` / `max_iter`. |
1879:+约束只接受 `{"rigid":"3-2-1"}`。`linear.rtol`、`max_iter` 若给出仍须为正；
1881:+说明这一点，记录的 `rtol` 仍是 case 声明值（缺省 `1e-12`）。
1950:+            "linear": {"preconditioner": "gamg", "rtol": 1e-12},
1970:+FAKE_CHILD_TIMEOUT_S = 120
1971:+FAKE_TIMEOUT_MODE_S = 5
2143:+                       "max_ratio": 100, "min_elems_per_layer": 1}, "timeout_s": FAKE_CHILD_TIMEOUT_S}
2329:+                record = self.invoke(params=dict(self.params, timeout_s=FAKE_TIMEOUT_MODE_S if mode == "timeout" else FAKE_CHILD_TIMEOUT_S), repeat=1)
2338:+                params = dict(self.params, data_class="real", timeout_s=FAKE_TIMEOUT_MODE_S if mode == "timeout" else FAKE_CHILD_TIMEOUT_S)
2497:+        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
2498:+        self.assertNotIn("max_iter", params["linear"])
2505:+        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
2552:+                "solver": {"linear": {"preconditioner": pc, "rtol": 1e-12}},
2592:+            "solver": {"linear": {"preconditioner": "jacobi", "rtol": 1e-12}},
2600:+                             linear={"preconditioner": "boomeramg", "rtol": 1e-7, "max_iter": 12})
2632:+        for linear in (None, {}, {"rtol": 1e-12}, *({"preconditioner": pc}
2659:+        for key, value in (("rtol", 0), ("rtol", -1.), ("rtol", True), ("rtol", math.inf),
2660:+                           ("max_iter", 0), ("max_iter", -1), ("max_iter", 1.5), ("max_iter", True)):
2877:+        case["solver"]["linear"]["rtol"] = 1e-7
2885:+                self.assertEqual(set(solver), {"name", "preconditioner", "rtol", "iterations", "final_residual"})
2886:+                self.assertTrue(math.isclose(solver["rtol"], 1e-7, rel_tol=1e-14, abs_tol=0.))
2960:+        case = driver._case(self.params(linear={"preconditioner": "gamg", "rtol": 1e-9}))
2963:+            {"name": "fvm.conduction", "preconditioner": "gamg", "rtol": 1e-9,
2965:+            {"name": "fvm.solid", "preconditioner": "gamg", "rtol": 1e-9,
2987:+        case["solver"]["linear"].update(rtol=.5, max_iter=1)
2990:+        self.assertIs(record["checks"]["C1"], False, "case rtol must not weaken the true-residual gate")
2994:+        self.assertRegex(notes, "rtol.*max_iter")
2998:+        self.assertIs(fresh["checks"]["C1"], True, "case max_iter=1 must not replace the 500-iteration gate")
3109:+        TIMEOUT 300 PROCESSORS 2 LABELS "solve;mpi;io;numerical;tierA"
3928:-                             rtol=linear.get("rtol", 1e-12),
3934:+        record["solver"] = [dict(name=p["solver"], rtol=linear.get("rtol", 1e-12),
3940:+                                 rtol=linear.get("rtol", 1e-12),
3959:+        note = "fem_vem.solid 不读 case 的 rtol/max_iter（product_thermoelastic.cpp:61-62）；主运行零右端不在本门范围"
```

| diff 行 | 逐行解释 |
| --- | --- |
| 1037 | 上游 #482 FEM/VEM 说明文档；不改变 FVM assembly 门。 |
| 1628 | 上游 #482 FEM/VEM 证据文档；该力学路径未用于 assembly。 |
| 1879 | 上游 #487 的 FEM/VEM 文档，说明参数验证；未修改 FVM 门。 |
| 1881 | 上游 #487 的 FEM/VEM 文档；缺省 rtol 仍为 1e-12。 |
| 1950 | P1 assembly 夹具显式 gamg，rtol 仍为 1e-12，无 max_iter。 |
| 1970 | 上游 #486 假子进程普通路径超时 120s；不是 CTest TIMEOUT 或求解迭代上限。 |
| 1971 | 上游 #486 假子进程超时测试用 5s；不是数值门。 |
| 2143 | 上游 #486 假进程参数使用普通路径超时常量。 |
| 2329 | 上游 #486 按超时模式选择假进程等待时间。 |
| 2338 | 上游 #486 的实数据类别错误路径使用同一假进程等待时间；未运行真实数据。 |
| 2497 | P1 单元断言验证后保持 gamg/1e-12。 |
| 2498 | P1 单元断言不得引入 max_iter。 |
| 2505 | P1 单元断言验证后保持 gamg/1e-12。 |
| 2552 | 上游 #487 FEM/VEM 单元输入，rtol=1e-12。 |
| 2592 | 上游 #487 FVM 默认输出兼容性单元输入，jacobi/1e-12。 |
| 2600 | 上游 #487 FEM/VEM 参数透传用例，测试其它合法参数；不用于 assembly。 |
| 2632 | 上游 #487 FEM/VEM 不受支持配置的拒绝用例。 |
| 2659 | 上游 #487 非正/非有限 rtol 拒绝用例。 |
| 2660 | 上游 #487 非法 max_iter 拒绝用例。 |
| 2877 | 上游 #487 FEM/VEM 报表参数用例，非 assembly 求解参数。 |
| 2885 | 上游 #487 FEM/VEM solver 字段集合契约断言。 |
| 2886 | 上游 #487 FEM/VEM 报表值契约断言，非数值验收门。 |
| 2960 | 上游 #487 FVM solver 报表兼容性用例。 |
| 2963 | 上游 #487 FVM 热场报表期望值；非实际 solver 容差改动。 |
| 2965 | 上游 #487 FVM 力场报表期望值；非实际 solver 容差改动。 |
| 2987 | 上游 #487 负向用例故意改变 case 声明值，验证不能弱化守卫。 |
| 2990 | 上游 #487 负向断言必须拒绝弱化后的真实残差。 |
| 2994 | 上游 #487 关于 rtol/max_iter 忽略口径的诊断断言。 |
| 2998 | 上游 #487 断言 case max_iter 不替代 FEM/VEM 固定 500 步门。 |
| 3109 | 上游 #490 新增 solve_np2_rerun_rank_exit 的超时；未改本卡/M3 既有测试 TIMEOUT。 |
| 3928 | 上游 #487 删除旧统一报表行，分入 FVM 与 FEM/VEM 分支。 |
| 3934 | 上游 #487 FEM/VEM 报表仍记录原 case rtol。 |
| 3940 | 上游 #487 FVM 分支报表恢复相同 rtol 缺省 1e-12。 |
| 3959 | 上游 #487 仅 FEM/VEM 分支诊断说明；assembly 仍走 FVM。 |

六个历史输入在 H helper 上直接求值（未新增或注册测试），全部匹配：

| 历史用例 | 实际 _expected_materials |
| --- | --- |
| region-only | copper |
| deduplicated regions+parts | copper, silicon, underfill |
| board+part | copper, fr4_eq |
| layer+regions | fr4_eq |
| excluded bodies | copper |
| duplicate parts | copper, silicon |

excluded bodies 用例中的铜来自显式请求的 part；被排除的层自身贡献为空。layer+regions 保留层材料 fr4_eq；没有改为将该层所有 region 材料并入。

## vv 标签历史比较（测试排除范围符合，提交范围不符合；实测）

按 2026-12-13 裁定 [U-20261213-052]，两侧执行相同 `-L vv -E '^realcase_real_case_(thermal|warpage)$'`；仅排除这两项。先 A，后 B（H），各运行一次，未使用 -LE 或其它排除项。以下四份注册原文均 exit 0；A/B 都从 40 项减少为 38 项，差集恰好为两项禁跑 kind。`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/registration-validation.json`。

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-baseline -N -L vv
```

原始输出：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/registration-A-list-all/output.log`。

```text
Test project /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-baseline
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

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-baseline -N -L vv -E '^realcase_real_case_(thermal|warpage)$'
```

原始输出：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/registration-A-list-excluded/output.log`。

```text
Test project /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-baseline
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

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation -N -L vv
```

原始输出：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/registration-B-list-all/output.log`。

```text
Test project /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation
  Test #361: vv_f1130_rehearsal_unit
  Test #362: vv_ctest_skip_audit_unit
  Test #363: vv_n21_ci_ledger_unit
  Test #364: gci_ref_literature
  Test #365: gci_ref_closed_form_vs_iterative
  Test #366: gci_ref_power_law_mms
  Test #367: gci_ref_poisson_mms
  Test #368: gci_ref_p_gates_b156159f
  Test #369: gci_ref_failure_branches
  Test #370: error_report_residual_multiplicative
  Test #371: error_report_sidecar_negative
  Test #372: vv_mac_highmem_accept_unit
  Test #373: vvccx_reference_json
  Test #374: vvccx_regen_l1
  Test #389: bimetal_timoshenko
  Test #390: bimetal_fem_vem_timoshenko
  Test #391: cutbim_cut_bimetal
  Test #394: f1130_uncut_cli_e2e
  Test #395: f1130_uncut_cli_records
  Test #396: vv_q2ref_cli
  Test #397: vv_q2ref_mesh_errors
  Test #398: vv_q2ref_point_exact
  Test #399: vv_q2ref_richardson_dual
  Test #400: vv_q2ref_same_point_pv
  Test #401: field_compare_fem_fvm
  Test #402: field_compare_outline_bbox
  Test #403: field_compare_ranks
  Test #404: field_compare_unit
  Test #406: vv_fvm_warpage_scheme_a_unit
  Test #447: odbcli_odbpp_cli_e2e
  Test #459: real_case_crosscheck_cli
  Test #460: real_case_crosscheck_gci
  Test #461: realcase_real_case_assembly
  Test #462: realcase_real_case_thermal
  Test #463: realcase_real_case_unit
  Test #464: realcase_real_case_warpage
  Test #478: synth_board_gen_geometry
  Test #479: synth_board_gen_params_table
  Test #480: synth_board_gen_errors
  Test #481: synth_board_gen_import_readback

Total Tests: 40
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation -N -L vv -E '^realcase_real_case_(thermal|warpage)$'
```

原始输出：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/registration-B-list-excluded/output.log`。

```text
Test project /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation
  Test #361: vv_f1130_rehearsal_unit
  Test #362: vv_ctest_skip_audit_unit
  Test #363: vv_n21_ci_ledger_unit
  Test #364: gci_ref_literature
  Test #365: gci_ref_closed_form_vs_iterative
  Test #366: gci_ref_power_law_mms
  Test #367: gci_ref_poisson_mms
  Test #368: gci_ref_p_gates_b156159f
  Test #369: gci_ref_failure_branches
  Test #370: error_report_residual_multiplicative
  Test #371: error_report_sidecar_negative
  Test #372: vv_mac_highmem_accept_unit
  Test #373: vvccx_reference_json
  Test #374: vvccx_regen_l1
  Test #389: bimetal_timoshenko
  Test #390: bimetal_fem_vem_timoshenko
  Test #391: cutbim_cut_bimetal
  Test #394: f1130_uncut_cli_e2e
  Test #395: f1130_uncut_cli_records
  Test #396: vv_q2ref_cli
  Test #397: vv_q2ref_mesh_errors
  Test #398: vv_q2ref_point_exact
  Test #399: vv_q2ref_richardson_dual
  Test #400: vv_q2ref_same_point_pv
  Test #401: field_compare_fem_fvm
  Test #402: field_compare_outline_bbox
  Test #403: field_compare_ranks
  Test #404: field_compare_unit
  Test #406: vv_fvm_warpage_scheme_a_unit
  Test #447: odbcli_odbpp_cli_e2e
  Test #459: real_case_crosscheck_cli
  Test #460: real_case_crosscheck_gci
  Test #461: realcase_real_case_assembly
  Test #462: realcase_real_case_unit
  Test #476: synth_board_gen_geometry
  Test #477: synth_board_gen_params_table
  Test #478: synth_board_gen_errors
  Test #479: synth_board_gen_import_readback

Total Tests: 38
```

完整执行 argv（JUnit 只保存结果）、退出码、临时目录和环境分别保存在各侧 command.json / metrics.json；完整 CTest 输出、LastTest.log、results.xml、wait4 time.txt 和逐后代 RSS 采样均保留。每侧独立 TMPDIR，观察器仍归档 assembly 记录；未运行禁跑 kind。启动内存/load、helper 刷新与 shim 路径在 vv-A-launch.log / vv-B-launch.log；Python 实际解析 cmake/ctest/ninja 均为 /workspace/tasks/shim/ 同名工具，见本次 environment.json。

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-baseline -L vv -E '^realcase_real_case_(thermal|warpage)$' --output-on-failure -j2 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/vv-A/results.xml
```

命令/环境、原文、CTest 日志、机器结果、资源证据目录：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/vv-A`。

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/build-confirmation -L vv -E '^realcase_real_case_(thermal|warpage)$' --output-on-failure -j2 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/vv-B/results.xml
```

命令/环境、原文、CTest 日志、机器结果、资源证据目录：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/vv-B`。

| 侧/提交 | Passed | Failed | Skipped | NotRun | exit | CTest 墙钟 s | 包装墙钟 s | 单进程采样峰值 MiB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A / 3785413d42c53e312fdd984d6f38952a2bf049f2 | 34 | 2 | 2 | 0 | 8 | 137.59 | 137.670380 | 933.734 |
| B / 0b975188babe4a21d5004570358cca0da7b7f010 | 35 | 1 | 2 | 0 | 8 | 153.37 | 153.456723 | 934.012 |

标签内 unit 实际 A=151 项、B=209 项，两侧均 OK、内部 0 skip。两侧采样均未触发 4096 MiB 单进程线；wait4 峰值 A=933.734 MiB、B=934.012 MiB，原文见各 time.txt。CTest exit 非零如实保留，不写成整套全通过。实测映射 A/B：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/status-map-A.json`、`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/status-map-B.json`；完整解析与规则比较：`/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/label-analysis.json`。

| 测试名 | A 状态 | B/H 状态 |
| --- | --- | --- |
| bimetal_fem_vem_timoshenko | Passed | Passed |
| bimetal_timoshenko | Passed | Passed |
| cutbim_cut_bimetal | Passed | Passed |
| error_report_residual_multiplicative | Passed | Passed |
| error_report_sidecar_negative | Passed | Passed |
| f1130_uncut_cli_e2e | Passed | Passed |
| f1130_uncut_cli_records | Passed | Passed |
| field_compare_fem_fvm | Failed | Failed |
| field_compare_outline_bbox | Skipped | Skipped |
| field_compare_ranks | Passed | Passed |
| field_compare_unit | Passed | Passed |
| gci_ref_closed_form_vs_iterative | Passed | Passed |
| gci_ref_failure_branches | Passed | Passed |
| gci_ref_literature | Passed | Passed |
| gci_ref_p_gates_b156159f | Passed | Passed |
| gci_ref_poisson_mms | Passed | Passed |
| gci_ref_power_law_mms | Passed | Passed |
| odbcli_odbpp_cli_e2e | Passed | Passed |
| real_case_crosscheck_cli | Passed | Passed |
| real_case_crosscheck_gci | Passed | Passed |
| realcase_real_case_assembly | Failed | Passed |
| realcase_real_case_unit | Passed | Passed |
| synth_board_gen_errors | Passed | Passed |
| synth_board_gen_geometry | Passed | Passed |
| synth_board_gen_import_readback | Passed | Passed |
| synth_board_gen_params_table | Passed | Passed |
| vv_ctest_skip_audit_unit | Passed | Passed |
| vv_f1130_rehearsal_unit | Passed | Passed |
| vv_fvm_warpage_scheme_a_unit | Passed | Passed |
| vv_mac_highmem_accept_unit | Passed | Passed |
| vv_n21_ci_ledger_unit | Passed | Passed |
| vv_q2ref_cli | Passed | Passed |
| vv_q2ref_mesh_errors | Passed | Passed |
| vv_q2ref_point_exact | Passed | Passed |
| vv_q2ref_richardson_dual | Passed | Passed |
| vv_q2ref_same_point_pv | Passed | Passed |
| vvccx_reference_json | Passed | Passed |
| vvccx_regen_l1 | Skipped | Skipped |
| realcase_real_case_thermal | 真实板 kind，本卡不运行，未验证，不算通过 | 真实板 kind，本卡不运行，未验证，不算通过 |
| realcase_real_case_warpage | 真实板 kind，本卡不运行，未验证，不算通过 | 真实板 kind，本卡不运行，未验证，不算通过 |

两项禁跑测试由 vv-int-rb1-real-board-first-run 覆盖。本次未新增测试名；缺失名称=[]，新增名称=[]，Passed→Failed/Skipped/NotRun={}，新增非 Passed={}。

未变的基线 Skipped：`field_compare_outline_bbox`, `vvccx_regen_l1`；两项均未计为通过。原始跳过原因与两侧完整失败输出保存在 `/workspace/vv-int-real-case-hold-release-verify-20261213T022819Z/evidence/vv-scope-20261213T064726Z/failure-disposition.json` 和各 LastTest.log / results.xml。

基线失败的处置（实测和读码分别列出）：

- `realcase_real_case_assembly`：A Failed→B Passed，A 原始失败行为 `{"verdict": "fail", "needs_attention": [], "notes": ["usage error: invalid or duplicate material id"]}`，归 P1 的重复材料阻塞。B 记录 verdict=pass、全部既有 checks=True；不是模糊转移。
- `field_compare_fem_fvm`：A Failed→B Failed；两侧完整失败输出仅将源码树绝对前缀统一后逐字相同（包括事件数字），三个相关文件的 SHA256 也相同。失败位于 `tests/integration/field_compare/fixtures.py:244`：`assert any(b"3-2-1 constrained_dofs=6 (3+2+1)" in log for log in logs), logs`。它是本次 A 已实际复现的既有失败，不是新增失败；按 brief 验收第 10 条的逐项比较规则保留，不计通过，不修、不重试。完整 `AssertionError:` 原行与 traceback 均存于两侧原始日志及 failure-disposition.json。
- `vvccx_regen_l1`：A/B 均因 `SKIP: ccx executable unavailable: ccx` 返回 77（内部 23 项、4 skipped）；mock 的依赖诊断与真实跳过区分，以最终实际依赖缺失行为为准。
- `field_compare_outline_bbox`：A/B 均 `SKIP: BLOCKED-BY #205 (column_gmg rejects outline without cut cells)`，返回 77。两项 JUnit 虽写 status=notrun，同时明确 `<skipped message="SKIP_RETURN_CODE=77">`，故与 CTest 原文一致分类为 Skipped；真实 NotRun=0。未将跳过改记通过。

历史映射中缺失项、Passed 退化、新增非 Passed 均为空；这只说明所测 A/H 的状态未退化。由于提交范围不符合，不能判定验收第 10 条满足，也不能据此解除 HOLD。CTest 两次 exit=8 与既有 Failed/Skipped 均原样保留。

## 2026-12-14 审查修正核验（实测）

审查开工树为 04f0b160c9ea580c4ac08c50e19e32b8fe62d24d；`git fetch origin` exit 0，origin/main 为 2985071ace6abbc96e6e05acb642d40bf5ec0971。本轮仅修改 README，在 `/workspace/chipcae-vv-int-real-case-hold-release-verify` 的既有 `build` 目录核验，未把当前工作树冒称原 H 或 P1 确认树。

刷新 `full-ctest-env.sh build /workspace/briefs/vv-int-real-case-hold-release-verify.md` 后恢复 `/workspace/tasks/shim` 到 PATH 首位。cache 为 Release，tests/HDF5/MFEM/ECAD/MPI/OCCT 均 ON；`cmake --build build -j2` exit 0（`ninja: no work to do`）。证据根：`/workspace/tasks/logs/vv-int-real-case-hold-release-verify-review-20261214`，构建输出为同目录 `build.log`。

`related-tests.sh --name vv-int-real-case-hold-release-verify` 未找到测试映射（原文 `related-tests.stderr`），未将空正则传给 CTest；按其提示仅运行 brief 明确命名的验收测试。注册查询仍恰为 realcase 两项与 M3 四项（`registration-realcase.log`、`registration-m3.log`）。实际 CTest 命令如下；JUnit 输出选项、环境与资源包装的完整命令保存在同目录 `tests.sh`、`tests.log`：

```bash
ctest --test-dir build -R '^realcase_real_case_unit$' --output-on-failure -j1
ctest --test-dir build -R '^realcase_real_case_assembly$' --output-on-failure -j1
ctest --test-dir build -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$' --output-on-failure -j1
```

unit 为 1/1 Passed，内部 212 项 OK、无 skip；assembly 以独立 TMPDIR 连续执行 3 次，均 Passed，日志无 SKIP/NEEDS-ATTENTION；M3 四项 4/4 Passed。共 8 次 CTest 执行全部 Passed，0 Failed/Skipped。每轮启动均满足内存/load 条件，单进程采样峰值最大 1111.898 MiB，未触发 4096 MiB 限制。各轮 `unit`、`assembly-1`、`assembly-2`、`assembly-3`、`m3` 子目录保留 output.log、LastTest.log、results.xml、metrics.json 和 wait4 time.txt。

本轮范围核验与证据保留检查：同目录 `scope-check.py`、`scope-before.log`、`scope-after.log`、`scope.json`、`verify.py`、`verification.json`。修正前核验因不合范围却声称解除而 exit 1，修正后 exit 0；历史 28 段命令/输出及 174 行表格逐字保留。本轮未重跑 vv 标签 A/B 比较，这些单树回归结果不能补足「只差 P1」的比较证据，HOLD 结论不变。

## 偏差、结论与首席解除顺序

按 brief 12-12 修订取代旧计划：P1 改为 #483；P2 #477 已合入；历史确认树只检出 main、不合并旧 HOLD 分支；A=P1 第一父提交。保留历史首次 TSIRM 失败，历史 H 已含 #492。2026-12-13 因 main 固定为同一 H、两源码树 HEAD 和 cache 与先前实施一致，续用已经创建和构建的两套树；先前已通过的独立验收只重新校验原始证据。该复用没有解决 A/H 只差 P1 的要求；2026-12-14 审查修正将此列为当前 HOLD 原因。

按 brief 12-13 修订 [U-20261213-052]，真实板 kind 的运行范围冲突已解决：仅以同一 -E 正则排除 thermal/warpage，四份完整清单证明无额外排除，A/B 实际各执行 38 项。该裁定没有豁免提交范围；测试清单与状态映射符合，仍不足以证明本卡验收满足。旧 brief-scope-conflict.json、全部原始失败与跳过记录保留。

唯一入库产物为本 README；没有改源码、测试、CMake、接口、schema、断言、门值或注册。无 C/C++ 修改，clang-format -i / --dry-run --Werror 不适用。未运行全量 CTest、真实板 kind 或 Mac；未 rebase/force-push、relaunch/card-launch、开 issue 或对外联系。所有脚本和原始日志留在仓库外。

解除顺序暂不启动。待比较范围协调并有符合口径的实跑证据后，才由首席执行：P1/P2 已合入 → 裁定旧 expected-materials-regions 与 assembly-dup-material 为 RETIRED 并移出 HOLD → via-annulus 执行 relaunch.sh --dry-run 后 RESUME=verify。本卡没有执行这些动作。

HOLD 保持，原因：A/H 不满足只差 P1 的比较范围，解除结论尚未建立。真实板未验证。Mac 未验证。
