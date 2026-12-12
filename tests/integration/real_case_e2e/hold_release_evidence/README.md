# 合成装配 E2E HOLD 解除证据（2026-12-13）

HOLD 保持，原因：M3 `solve_fvm_default_amg` 实测 Failed；完整 vv 标签 A/B 尚未执行，thermal/warpage 禁跑条款与 `-L vv` 要求的冲突未获裁定。不是前置未满足，也不是全部验收通过。

**实测**：本次 Git 查询、两套干净 Release 构建、单元、三次 assembly、M3 与归档核验。**读码结论**：门的静态对照及分支语义。**引用，未复测**：下文 jacobi 探针及历史 vv 状态；不计入本次通过数。真实板未验证。Mac 未验证。

## 基线与提交

| 对象 | 完整 SHA | 父提交 |
| --- | --- | --- |
| 开工 HEAD（提交树） | d51b66e0af045a1fab600da7d2c933f894fd7f84 | c6eedfc0ba1e6bf1f1b5b8158c35c8ab444a4e71 362431cb118a2eae8a67a5b41e8596e703a59c2b |
| M / H：本次 fetched origin/main | 362431cb118a2eae8a67a5b41e8596e703a59c2b | 0b6f1b0e6f1fb6e3156fad42b2c338c7c52c9bf3 |
| A：P1 第一父提交 | 3785413d42c53e312fdd984d6f38952a2bf049f2 | d35818f3bebf480c7f1ead935efdd7b24927df49 |
| P1：assembly-e2e-unblock / #483 | 4e048294db17e0de48293ada7cc6fb550c805ff6 | 3785413d42c53e312fdd984d6f38952a2bf049f2 |
| P2：footprint.box / #477 | 4c9b1aa3bed903e05b5f654538fa32188033c2b5 | e87e415428ad830c06834bb62a4a618ee57a5963 |
| 旧 expected-materials 远端 head | 2bf7c38d6aefecdc14c5d267a48f7590db10288e | c3453dee18c8e682b3639a5506874170f041be93 |
| 旧 dup-material 远端 head | fcef228d8e06cd1b6341b7a77b93e7bf4dfb0b32 | f1a66ae360809a2d8049e778db20c872e65e9e7e |
| M3 #425 | 168d6eb73dfc63c88a708ddcbbad5322d1da2474 | a2ebc38724ed71c12911deb840175f14b201373e |
| M3 #434 | 03dbe5f6f02628c7f463b46b566dc3b9319fa3ee | c0b1cc414257cd875f5c60fb967d19c1ac656bb7 |

`git fetch origin` exit 0；P1/P2 对 H 的 `git merge-base --is-ancestor` 均 exit 0，M3 两项同样为 0。P1/P2 已合入条件满足，未另查询或声称 ci-ok 结果。旧 HOLD 分支仍可查询，但修订已禁止合入它们。原始 Git 命令、输出和退出码：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/preflight.json`、`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/m3-ancestry.json`。

确认树：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/confirmation`，普通 detached 检出 H，无 merge/cherry-pick/补丁；基线：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/baseline`，检出 A。两个 worktree 都是新建，未推进既有工作树。M=H 是修订要求；A≠H，A 是 #483 的第一父提交。

A→H 除 P1 外还含 #484–#489 的上游改动（包括单元中断加固、FVM np2 JSON 传输和 FEM/VEM 驱动适配），因此“差别只有 P1”并不成立；完整 diff 保留，不把结果归因于 P1 单一因素。

## 完整命令与配置

以下外部脚本、原始日志及 JSON 全留在 `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence`，不入库；唯一提交产物是本 README。`configure.sh` 的全部选项如下，对 A/H 两树相同。

```bash
RUN=/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z
E="$RUN/evidence"
BRIEF=/workspace/briefs/vv-int-real-case-hold-release-verify.md
git fetch origin
bash "$E/configure.sh" "$RUN/confirmation" "$RUN/build-confirmation"
bash "$E/configure.sh" "$RUN/baseline" "$RUN/build-baseline"
```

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
  -DFETCHCONTENT_SOURCE_DIR_CLIPPER2=/workspace/tasks/build-solve-ls-realcase-e2e-amg-default-tdd-release/_deps/clipper2-src \
  -DFETCHCONTENT_SOURCE_DIR_EXPAT=/workspace/tasks/build-solve-ls-realcase-e2e-amg-default-tdd-release/_deps/expat-src \
  -DFETCHCONTENT_SOURCE_DIR_MINIZ=/workspace/tasks/build-solve-ls-realcase-e2e-amg-default-tdd-release/_deps/miniz-src \
  -DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE=/workspace/tasks/build-solve-ls-realcase-e2e-amg-default-tdd-release/apps/chipcae-solve/chipcae-solve \
  -DCHIPCAE_REGION_UNION_COMPARISON_BASE=520c9b5b23c6dd642634f0fde40a17d0d2b40831 \
  -DFETCHCONTENT_SOURCE_DIR_YAML-CPP=/workspace/tasks/build-solve-ls-realcase-e2e-amg-default-tdd-release/_deps/yaml-cpp-src
```

```bash
eval "$(/workspace/tasks/full-ctest-env.sh "$build_dir" "$BRIEF")"
export PATH=/workspace/tasks/shim:$PATH
export LD_LIBRARY_PATH=/workspace/deps-petsc-3.24.3/petsc/lib:${LD_LIBRARY_PATH:-}
cmake --build "$build_dir" -j2
cmake --build "$build_dir" --target sp4_step_fixtures -j2
```

环境 helper 在 configure 前、configure 后以及每次测试前执行；helper 后重新把 shim 放到 PATH 首位。上面构建前同样刷新环境；所有 cmake/ctest/ninja 都以普通命令名经 shim 排队，未终止排队命令。开工归档的 `free -g` available=6 GB、load1=4.70（此前 load1=7.08 时未启动构建）；每个 configure/build/test 启动前再次等待 MemAvailable≥4 GiB 且 load1≤6，逐次读数保存在各 launch/configure 日志。

第一次确认树配置 exit 1：缺 PieceUnion 参照参数（CMake 明确要求），未开始构建或测试；按既有工作配置补齐两个参照参数后，A/H configure、build、fixture target 均 exit 0。保留首次错误；没有重跑失败验收。构建日志最后的进度编号为 765/766；外部证据脚本曾错误要求出现字面 766/766，校验 exit 1 已记入 `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/build-results.json`，以工具会话 exit 0 为构建结论，未因此重构建。

| 配置/运行时 | A 与 H 的实际值 |
| --- | --- |
| 构建/编译器 | Release；/usr/bin/cc、/usr/bin/c++；C/C++ compiler launcher=ccache |
| CHIPCAE_BUILD_TESTS / HDF5 / MFEM / ECAD / MPI / OCCT / JSONCONS | 全部 ON |
| 独立 PETSC / HYPRE 开关 | OFF；MFEM_USE_PETSC、MFEM_USE_MPI、MFEM_USE_LAPACK 均 ON，实际链接 PETSc 3.24.3 |
| 依赖前缀 | /workspace/deps/jsoncons;/workspace/deps/istepcli-occt76/usr;/workspace/deps/ctecontract-hdf5;/workspace/tools/env |
| MFEM_DIR | /workspace/deps-petsc-3.24.3/mfem/lib/cmake/mfem |
| MPI launcher | /workspace/tools/env/bin/mpiexec；Open MPI 5.0.11 |
| Python | /workspace/tools/env/bin/python3.12；numpy 2.5.5、h5py 3.16.0 |
| 四个执行文件 | chipcae-solve、chipcae-import、chipcae-preview、sp4_step_fixtures 全存在，ldd exit 0 且无 not found |
| 工具解析 | cmake/ctest/ninja → /workspace/tasks/shim/ 下同名包装器 |

完整有效 cache、ldd、Python/MPI 输出：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/environment.json`；逐项相同配置核对：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/configuration-comparison.json`；原始 cache：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/baseline-CMakeCache.txt`、`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/confirmation-CMakeCache.txt`。构建原文：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/configure-build-baseline.log`、`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/configure-build-confirmation-corrected.log`；首次错误：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/configure-build-confirmation.log`。

## 注册与运行原文摘要

原始注册输出（exit 0）：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/registration-realcase/output.log`。

```text
Test project /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-confirmation
  Test #460: realcase_real_case_assembly
  Test #462: realcase_real_case_unit

Total Tests: 2
```

原始注册输出（exit 0）：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/registration-m3/output.log`。

```text
Test project /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-confirmation
  Test  #50: solve_fvm_thermal
  Test  #55: solve_fvm_elastic
  Test #306: solve_fvm_default_amg
  Test #404: fvm_fvm_case_e2e

Total Tests: 4
```

解析确认 realcase 恰为指定 2 个名称，M3 恰为指定 4 个名称，无缺项。以下是实际完整 argv；JUnit 选项仅保存机器结果，未改变测试内容或门。每次测试前均经 test.sh 恢复环境并检查资源；每项的 command.json 保存 TMPDIR 与运行环境。

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-confirmation -N -R '^(realcase_real_case_unit|realcase_real_case_assembly)$'
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-confirmation -R '^realcase_real_case_unit$' --output-on-failure -j1 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/unit/results.xml
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-confirmation -R '^realcase_real_case_assembly$' --output-on-failure -j1 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-1/results.xml
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-confirmation -R '^realcase_real_case_assembly$' --output-on-failure -j1 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-2/results.xml
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-confirmation -R '^realcase_real_case_assembly$' --output-on-failure -j1 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-3/results.xml
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-confirmation -N -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$'
```

```bash
ctest --test-dir /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-confirmation -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$' --output-on-failure -j1 --output-junit /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/m3/results.xml
```

| 运行 | 实际状态 | exit | CTest s | 包装墙钟 s | 采样单进程峰值 MiB | GNU time 最大 RSS MiB |
| --- | --- | --- | --- | --- | --- | --- |
| unit | realcase_real_case_unit: Passed | 0 | 117.53 | 199.778322 | 75.922 | 75.922 |
| assembly-1 | realcase_real_case_assembly: Passed | 0 | 18.97 | 19.067633 | 221.031 | 221.719 |
| assembly-2 | realcase_real_case_assembly: Passed | 0 | 17.56 | 17.592030 | 220.570 | 221.816 |
| assembly-3 | realcase_real_case_assembly: Passed | 0 | 17.42 | 17.516567 | 220.613 | 221.738 |
| m3 | solve_fvm_thermal: Passed, solve_fvm_elastic: Passed, solve_fvm_default_amg: Failed, fvm_fvm_case_e2e: Passed | 8 | 383.37 | 383.626030 | 1113.320 | 1113.469 |

unit 的 LastTest.log 原文为 `Ran 209 tests in 117.162s` 与 `OK`，内部 skipped=0；包装墙钟含共享 slot 等待，不能将其与纯测试墙钟混用。三次 assembly 都 Passed、非 Skipped，输出无 SKIP/NEEDS-ATTENTION。20 ms 名义间隔监测每个后代，超 4096 MiB 即终止；本次均未触发。采样可能遗漏短命进程峰值，GNU time 与 driver wait4 数值同时保留，不把采样值称为连续精确峰值。

- `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/unit/output.log`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/unit/LastTest.log`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/unit/results.xml`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/unit/metrics.json`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/unit/time.txt`。

- `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-1/output.log`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-1/LastTest.log`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-1/results.xml`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-1/metrics.json`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-1/time.txt`。

- `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-2/output.log`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-2/LastTest.log`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-2/results.xml`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-2/metrics.json`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-2/time.txt`。

- `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-3/output.log`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-3/LastTest.log`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-3/results.xml`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-3/metrics.json`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-3/time.txt`。

- `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/m3/output.log`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/m3/LastTest.log`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/m3/results.xml`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/m3/metrics.json`；`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/m3/time.txt`。

### 首次 M3 失败与停止

`solve_fvm_default_amg` 的第一个 TSIRM 子例 `ksp-selected-jacobi-np1` 在 tests/solve/test_fvm_default_amg.py:81 失败；这是 M3 的既有预条件子观测用例，不是本卡 assembly 的 jacobi 对照。完整失败行：

```text
3/4 Test #306: solve_fvm_default_amg ............***Failed    1.79 sec
AssertionError: solver exit=1
[0]PETSC ERROR: Internal error, solver returned without setting converged reason
chipcae-solve: fvm/thermal: INTERNAL: PETSc KSPSolve failed
```

```text
PETSC_OPTIONS='-fvm_thermal_ksp_type tsirm -fvm_thermal_ksp_view -fvm_thermal_ksp_ksp_rtol 1e-14 -fvm_thermal_ksp_pc_type jacobi'
```

测试自身在 tests/solve/test_fvm_default_amg.py:260–264 设置这些选项；父环境 PETSc/FVM 选项为空（`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/parent-petsc-env.json`）。记录中的请求参数不是成功观测到的 PC；该子例尚未获得成功 solver 事件。按 brief 归“其它新问题”，不是缺注册/Skipped，也不改称“前置未满足”。根因未确定，未证明是 PETSc 版本缺陷、P1 回归或材料错误；A/H 的该测试和 thermal.cpp 逐字相同，但未重跑基线来推断归因。首次失败原文、命令与 exit 1 保留在 M3 日志，CTest 组 exit 8。

发现失败后不重试、不调参、不更换依赖、不修改源码/测试；让已经启动的四项命令结束，然后停止新增运行测试。因此仓库外 jacobi 草稿仅备好，未执行；vv 标签运行也未执行。

## 合成装配记录与收敛（实测）

仓库外文件系统观察器已先做复制/清理同步预检（`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/capture-probe/result.json`，exit 0、complete=true）。外部 sitecustomize 只在临时目录 cleanup 时发请求并等待独立 observer 完整复制；复制完成后才调用原 cleanup。没有改测试文件、求解参数或断言。归档后核对全部 inputs 哈希、重算三个运行 digest，并交叉核对每个 FVM_LINEAR 与对应 solver 事件的 iterations/residual；每次归档 94 文件。

核验和逐运行事件：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/acceptance-analysis.json`；所有文件的大小/SHA256：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/archive-inventory.json`。三次完成记录：

- `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-1/archive/chipcae-realcase-e2e-ivchw6sa/outputs/20261213_362431c/assembly/run_record.json`。

- `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-2/archive/chipcae-realcase-e2e-2s4zx4aa/outputs/20261213_362431c/assembly/run_record.json`。

- `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/assembly-3/archive/chipcae-realcase-e2e-e4xsu_rt/outputs/20261213_362431c/assembly/run_record.json`。

每次 verdict=pass；C1–C10、A1–A3、W1/W2/W4 均严格为 True；np1_r1/r2 digest 逐字相同，np2_r1 存在。既有 C8 以 1e-8 比较，未新增 M3 迭代上限作为 assembly 门。lid/stiffener 存在、footprint.box 无 polygon、材料成员、零 cut cells、整数 welded_interfaces 与适用的均匀 T_ref 零位移断言均原样执行。

| 运行 | stack SHA256 | layers / regions | expected / HDF5 present | welded / cut | driver 最大子进程 RSS MiB |
| --- | --- | --- | --- | --- | --- |
| assembly-1 | 5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7 | 5 / 6 | ['copper'] / ['copper', 'fr4_eq'] | 1 / 0 | 221.719 |
| assembly-2 | 5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7 | 5 / 6 | ['copper'] / ['copper', 'fr4_eq'] | 1 / 0 | 221.816 |
| assembly-3 | 5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7 | 5 / 6 | ['copper'] / ['copper', 'fr4_eq'] | 1 / 0 | 221.738 |

| 运行 | np1_r1 digest | np1_r2 digest | np2_r1 digest |
| --- | --- | --- | --- |
| assembly-1 | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | d4bcb22c183e8f1f41b5deb1a7ae9a9131cb08d3e2b203cae1ac4e9b9fccbca7 |
| assembly-2 | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | d4bcb22c183e8f1f41b5deb1a7ae9a9131cb08d3e2b203cae1ac4e9b9fccbca7 |
| assembly-3 | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | 067916b9e2a2fa467283b2be90bb5c8db800ae7ba333a9d39c5a3c3b903ef3cb | d4bcb22c183e8f1f41b5deb1a7ae9a9131cb08d3e2b203cae1ac4e9b9fccbca7 |

三次归档的 record.commit 均为确认树 H；实际网格 hex/cut 分别为 (10432, 0), (10432, 0), (10432, 0)；原夹具 mesh 输入 4×4、levels=0 未改。

实际 _expected_materials 为 {copper}，HDF5 为 {copper, fr4_eq}；保留 `set(expected) <= present`，并由 assembly 另行要求 {copper, fr4_eq} <= present。未将实际 expected 回填成另一个集合。W4 两场迭代/残差均为 0，VTKHDF hex/cut 位移全为精确 0。

| 验收运行 | np / repetition / auxiliary | field | 实际 PC | iterations | solver final_residual |
| --- | --- | --- | --- | --- | --- |
| assembly-1 | auxiliary/W4/np1_r1 | thermal | hypre | 0 | 0 |
| assembly-1 | auxiliary/W4/np1_r1 | elastic | gamg | 0 | 0 |
| assembly-1 | np1_r1 | thermal | hypre | 15 | 7.1773616057458075e-13 |
| assembly-1 | np1_r1 | elastic | gamg | 89 | 6.1519350731353048e-12 |
| assembly-1 | np1_r2 | thermal | hypre | 15 | 7.1773616057458075e-13 |
| assembly-1 | np1_r2 | elastic | gamg | 89 | 6.1519350731353048e-12 |
| assembly-1 | np2_r1 | thermal | hypre | 16 | 4.0844024414772485e-13 |
| assembly-1 | np2_r1 | elastic | gamg | 90 | 6.4128209220897882e-12 |
| assembly-2 | auxiliary/W4/np1_r1 | thermal | hypre | 0 | 0 |
| assembly-2 | auxiliary/W4/np1_r1 | elastic | gamg | 0 | 0 |
| assembly-2 | np1_r1 | thermal | hypre | 15 | 7.1773616057458075e-13 |
| assembly-2 | np1_r1 | elastic | gamg | 89 | 6.1519350731353048e-12 |
| assembly-2 | np1_r2 | thermal | hypre | 15 | 7.1773616057458075e-13 |
| assembly-2 | np1_r2 | elastic | gamg | 89 | 6.1519350731353048e-12 |
| assembly-2 | np2_r1 | thermal | hypre | 16 | 4.0844024414772485e-13 |
| assembly-2 | np2_r1 | elastic | gamg | 90 | 6.4128209220897882e-12 |
| assembly-3 | auxiliary/W4/np1_r1 | thermal | hypre | 0 | 0 |
| assembly-3 | auxiliary/W4/np1_r1 | elastic | gamg | 0 | 0 |
| assembly-3 | np1_r1 | thermal | hypre | 15 | 7.1773616057458075e-13 |
| assembly-3 | np1_r1 | elastic | gamg | 89 | 6.1519350731353048e-12 |
| assembly-3 | np1_r2 | thermal | hypre | 15 | 7.1773616057458075e-13 |
| assembly-3 | np1_r2 | elastic | gamg | 89 | 6.1519350731353048e-12 |
| assembly-3 | np2_r1 | thermal | hypre | 16 | 4.0844024414772485e-13 |
| assembly-3 | np2_r1 | elastic | gamg | 90 | 6.4128209220897882e-12 |

每个 np/重复/field 的 fallback 列表均为空：未观察 FVM_LINEAR_FALLBACK。热场实际 hypre、力场实际 gamg；record 的请求值 gamg 未用作实际 PC 的证据。

### jacobi 并列证据

| 证据口径 | 配置/对象 | 热场 | 力场 |
| --- | --- | --- | --- |
| 实测 | 本卡 assembly gamg 请求，np1_r1/r2（各三轮） | hypre，15；7.1773616057458075e-13 | gamg，89；6.1519350731353048e-12 |
| 引用，未复测 | brief 12-12 vv assembly jacobi 探针 | 500，reason=-3，true_residual=2.2658280299781706e-05 | 该探针热场即失败，未给力场值 |
| 引用，未复测 | brief 所引历史 M3 jacobi 证据 | 783 步 | 1044 步 |
| 未执行 | 本卡仓库外 jacobi-draft.py | M3 首败后停止；没有本卡实测值 | 没有本卡实测值 |

引用来源为 /workspace/briefs/vv-int-real-case-hold-release-verify.md 的依据与比较口径第 4 条；其原始探针不是本卡验收。草稿只删除 assembly_params 的 linear 键，diff 留于 `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/jacobi-draft.diff`；未运行，不能宣称完成实测对照。

## 门与材料口径对照（读码及归档核验）

完整命令输出：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/diff-stat.log`、`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/diff-full.log`、`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/diff-p1.log`、`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/sensitive-diff.log`；AST/逐文件对照：`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/static-results.json`、`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/unchanged-fvm-gates.log`。

```bash
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2...362431cb118a2eae8a67a5b41e8596e703a59c2b --stat
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2...362431cb118a2eae8a67a5b41e8596e703a59c2b
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2...362431cb118a2eae8a67a5b41e8596e703a59c2b | rg -n '^[-+].*(rtol|max_iter|PARALLEL_RTOL|energy_imbalance|synthetic_noncut_warpage_rtol|TIMEOUT|SKIP|xfail)'
```

```text
 .github/workflows/ci.yml                           |    8 +-
 .github/workflows/mac-pr482-coarse-lu.yml          |  190 ++++
 mesh/background/src/tensor_grid.cpp                |    3 +-
 tests/integration/fvm_case_e2e/fvm_case_util.py    |   49 +-
 .../integration/fvm_case_e2e/test_fvm_case_e2e.py  |   41 +
 tests/integration/mesh_p1/thickness_levels.cpp     |    2 +-
 tests/integration/real_case_e2e/README.md          |   60 ++
 .../real_case_e2e/test_real_case_assembly.py       |    3 +
 .../real_case_e2e/test_real_case_unit.py           | 1008 +++++++++++++++++++-
 .../region_ls/test_plan_axes_ceil_roundoff.cpp     |   76 ++
 tools/vv/real_case_e2e.py                          |  211 +++-
 11 files changed, 1594 insertions(+), 57 deletions(-)
```

| 门/断言 | 实际值与对照 |
| --- | --- |
| assembly linear | P1 引入 gamg；rtol 未改=1e-12；max_iter 未写，thermal.hpp 默认 500 未改 |
| 热场残差守卫 | thermal.cpp A/H 逐字相同；现 :439、:522 保留有限真残差及 configured_rtol*bnorm 判定；:573 起非收敛返回错误 |
| 力场残差/迭代守卫 | solvers/fvm/elastic/src/elastic.cpp A/H 逐字相同 |
| C7 / C8 | 重复 digest 全等未改；PARALLEL_RTOL=1e-8、_parallel_check AST 未改，np2 保留 |
| A2 | _material_membership AST 未改；包含方向未改；assembly 的双材料断言未改 |
| 能量 / warpage 容差 | _check_c4 AST 未改=1e-9；synthetic_noncut_warpage_rtol=.05 未改 |
| CTest TIMEOUT / SKIP | realcase CMakeLists 逐字相同，TIMEOUT=1800、SKIP_RETURN_CODE=77；无新增 xfail |
| assembly 检查 | inspect_assembly AST A/H 全等；未改区域计数/几何/零位移断言 |
| M3 独有门 | test_fvm_default_amg.py 逐字未改；thermal_limit hypre 50/其它 250，elastic 250、l_shape 500；因 TSIRM 首例失败，不声称这些后续用例通过 |

上游 #487 增加 FEM/VEM 的条件分支与相应断言，默认 FVM 分支保留原口径；本卡 assembly 未请求 mechanics=fem_vem。上游 #486 改的是单元假子进程等待时间（普通 120s、超时模式 5s），不是 CTest TIMEOUT 或数值门。上述上游差异必须保留披露，不能笼统声称 A→H 每一行测试代码都未变化。

敏感行原始输出及逐行解释（编号是 diff-full 输出行号）：

```text
408:+约束只接受 `{"rigid":"3-2-1"}`。`linear.rtol`、`max_iter` 若给出仍须为正；
410:+说明这一点，记录的 `rtol` 仍是 case 声明值（缺省 `1e-12`）。
479:+            "linear": {"preconditioner": "gamg", "rtol": 1e-12},
499:+FAKE_CHILD_TIMEOUT_S = 120
500:+FAKE_TIMEOUT_MODE_S = 5
672:+                       "max_ratio": 100, "min_elems_per_layer": 1}, "timeout_s": FAKE_CHILD_TIMEOUT_S}
858:+                record = self.invoke(params=dict(self.params, timeout_s=FAKE_TIMEOUT_MODE_S if mode == "timeout" else FAKE_CHILD_TIMEOUT_S), repeat=1)
867:+                params = dict(self.params, data_class="real", timeout_s=FAKE_TIMEOUT_MODE_S if mode == "timeout" else FAKE_CHILD_TIMEOUT_S)
1026:+        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
1027:+        self.assertNotIn("max_iter", params["linear"])
1034:+        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
1081:+                "solver": {"linear": {"preconditioner": pc, "rtol": 1e-12}},
1121:+            "solver": {"linear": {"preconditioner": "jacobi", "rtol": 1e-12}},
1129:+                             linear={"preconditioner": "boomeramg", "rtol": 1e-7, "max_iter": 12})
1161:+        for linear in (None, {}, {"rtol": 1e-12}, *({"preconditioner": pc}
1188:+        for key, value in (("rtol", 0), ("rtol", -1.), ("rtol", True), ("rtol", math.inf),
1189:+                           ("max_iter", 0), ("max_iter", -1), ("max_iter", 1.5), ("max_iter", True)):
1406:+        case["solver"]["linear"]["rtol"] = 1e-7
1414:+                self.assertEqual(set(solver), {"name", "preconditioner", "rtol", "iterations", "final_residual"})
1415:+                self.assertTrue(math.isclose(solver["rtol"], 1e-7, rel_tol=1e-14, abs_tol=0.))
1489:+        case = driver._case(self.params(linear={"preconditioner": "gamg", "rtol": 1e-9}))
1492:+            {"name": "fvm.conduction", "preconditioner": "gamg", "rtol": 1e-9,
1494:+            {"name": "fvm.solid", "preconditioner": "gamg", "rtol": 1e-9,
1516:+        case["solver"]["linear"].update(rtol=.5, max_iter=1)
1519:+        self.assertIs(record["checks"]["C1"], False, "case rtol must not weaken the true-residual gate")
1523:+        self.assertRegex(notes, "rtol.*max_iter")
1527:+        self.assertIs(fresh["checks"]["C1"], True, "case max_iter=1 must not replace the 500-iteration gate")
2012:-                             rtol=linear.get("rtol", 1e-12),
2018:+        record["solver"] = [dict(name=p["solver"], rtol=linear.get("rtol", 1e-12),
2024:+                                 rtol=linear.get("rtol", 1e-12),
2043:+        note = "fem_vem.solid 不读 case 的 rtol/max_iter（product_thermoelastic.cpp:61-62）；主运行零右端不在本门范围"
```

| diff 行 | 解释 |
| --- | --- |
| 408 | 上游 #487 的 FEM/VEM 文档，说明参数验证；未修改 FVM 门。 |
| 410 | 上游 #487 的 FEM/VEM 文档；缺省 rtol 仍为 1e-12。 |
| 479 | P1 assembly 夹具显式 gamg，rtol 仍为 1e-12，无 max_iter。 |
| 499 | 上游 #486 假子进程普通路径超时 120s；不是 CTest TIMEOUT 或求解迭代上限。 |
| 500 | 上游 #486 假子进程超时测试用 5s；不是数值门。 |
| 672 | 上游 #486 假进程参数使用普通路径超时常量。 |
| 858 | 上游 #486 按超时模式选择假进程等待时间。 |
| 867 | 上游 #486 的实数据类别错误路径使用同一假进程等待时间；未运行真实数据。 |
| 1026 | P1 单元断言夹具精确 gamg/1e-12。 |
| 1027 | P1 单元断言不得引入 max_iter。 |
| 1034 | P1 单元断言验证后保持 gamg/1e-12。 |
| 1081 | 上游 #487 FEM/VEM 单元输入，rtol=1e-12。 |
| 1121 | 上游 #487 FVM 默认输出兼容性单元输入，jacobi/1e-12。 |
| 1129 | 上游 #487 FEM/VEM 参数透传用例，测试其它合法参数；不用于 assembly。 |
| 1161 | 上游 #487 FEM/VEM 不受支持配置的拒绝用例。 |
| 1188 | 上游 #487 非正/非有限 rtol 拒绝用例。 |
| 1189 | 上游 #487 非法 max_iter 拒绝用例。 |
| 1406 | 上游 #487 FEM/VEM 报表参数用例，非 assembly 求解参数。 |
| 1414 | 上游 #487 FEM/VEM solver 字段集合契约断言。 |
| 1415 | 上游 #487 FEM/VEM 报表值契约断言，非数值验收门。 |
| 1489 | 上游 #487 FVM solver 报表兼容性用例。 |
| 1492 | 上游 #487 FVM 热场报表期望值；非实际 solver 容差改动。 |
| 1494 | 上游 #487 FVM 力场报表期望值；非实际 solver 容差改动。 |
| 1516 | 上游 #487 负向用例故意改变 case 声明值，验证不能弱化守卫。 |
| 1519 | 上游 #487 负向断言必须拒绝弱化后的真实残差。 |
| 1523 | 上游 #487 关于 rtol/max_iter 忽略口径的诊断断言。 |
| 1527 | 上游 #487 断言 case max_iter 不替代 FEM/VEM 固定 500 步门。 |
| 2012 | 上游 #487 删除旧统一报表行，分入 FVM 与 FEM/VEM 分支。 |
| 2018 | 上游 #487 FEM/VEM 报表仍记录原 case rtol。 |
| 2024 | 上游 #487 FVM 分支报表恢复相同 rtol 缺省 1e-12。 |
| 2043 | 上游 #487 仅 FEM/VEM 分支诊断说明；assembly 仍走 FVM。 |

六个历史输入在确认树 helper 上直接求值的结果如下（无 solver、未新增或注册测试）；包含 omitted body / explicit board 及被排除 body 的语义见 `/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/static-results.json`。

| 历史口径 | 实际输出 | 匹配 |
| --- | --- | --- |
| region-only | copper | True |
| deduplicated regions+parts | copper, silicon, underfill | True |
| board+part | copper, fr4_eq | True |
| layer+regions | fr4_eq | True |
| excluded bodies | copper | True |
| duplicate parts | copper, silicon | True |

## vv 标签比较与未完成项

`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/registration-vv-A/output.log`：

```text
Test project /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-baseline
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

`/workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/evidence/registration-vv-H/output.log`：

```text
Test project /workspace/vv-int-real-case-hold-release-verify-20261212T133625Z/build-confirmation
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

A/H 注册各 40 项，名称集合相同；原始查询包括 realcase_real_case_thermal 与 realcase_real_case_warpage。完整 -L vv 会运行明确禁跑的两个 kind，不能静默过滤，也不能重写 CMake 标签。本次已向用户提出范围澄清，未收到允许执行的答复；M3 首次失败后也按要求停止了新增运行测试。

`ctest --test-dir <A或H的build> -L vv --output-on-failure -j2` 均未执行；实际状态映射 A/B 未产生，不能判断缺项、Passed→Failed/Skipped/NotRun 或新增用例是否全 Passed。这里的“未执行”不是把 CTest NotRun 或 Skipped 记成 Passed。

历史引用（非本次 A/B）：/workspace/tasks/logs/v-int-real-case-assembly-e2e-unblock-evidence/impl-vv-comparison.json 记录 field_compare_fem_fvm 在旧 A/B 均 Failed；vvccx_regen_l1、field_compare_outline_bbox 均 Skipped，不能计为通过。历史 B 还出现 realcase_real_case_unit 退化；本次独立 unit 的 209 项通过不能代替本次 -j2 标签比较，也不能抹掉历史首次失败。当前 A/H 的这些状态与转移待实跑裁定。

## 偏差、结论与解除顺序

按 12-12 修订替代旧计划：退役的默认 AMG 卡不是前置；不再合并旧 HOLD 分支；确认树直接检出已含 P1/P2 的 main；基线改为 P1 第一父提交。没有新增失败验收提交、重写历史、手工补丁或改变任何断言。

M3 首败触发停止：jacobi 实测、vv 执行和 A/B 状态判定未完成；不得把已通过的 unit/三次 assembly 当成整卡通过。唯一改动为本 README。没有 C/C++ 改动，已确认 clang-format 23.1.5；-i / --dry-run --Werror 不适用。未运行全量 CTest、真实板 kind 或 Mac 命令；未 push、relaunch/card-launch、开 issue 或对外联系。

将来所有必要验收通过后，由首席执行修订顺序：P1/P2 已合入 → 裁定旧 expected-materials-regions 与 assembly-dup-material 为 RETIRED 并移出 HOLD → via-annulus 做 relaunch.sh --dry-run 后 RESUME=verify。本卡未执行这些动作。

HOLD 保持，原因：M3 solve_fvm_default_amg Failed；vv 标签范围冲突未裁定且 A/B 未实跑；jacobi 本卡实测对照未执行。真实板未验证。Mac 未验证。
