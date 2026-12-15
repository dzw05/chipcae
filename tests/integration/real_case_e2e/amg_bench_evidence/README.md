# 合成真实板夹具 FVM AMG 收敛基准

## 基线与环境

本报告只测既有合成夹具（data_class=synthetic），未使用真实算例。**实测**基线是开工 `git fetch origin` 后固定的 `a70dd6fdf1021d86828d85f33d2589d23cf7913a`；任务本轮接续 HEAD 为 `ab961d2334174c9431239c18c3e5a02a1993960f`。执行日期 2026-12-15（Asia/Shanghai），Linux box。唯一入库产物为本文件。

所有下列相对证据路径均相对于 box 草稿根 `S=/workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/`，不随仓库发布。源码是 main 的 `git archive` 导出 `S/source`，新建 Release 构建为 `S/build-release`，未复用旧二进制或构建缓存。仅参考旧构建的依赖位置。为让既有驱动的 C10 获得真实提交号，给导出树补了指向该固定 SHA 的本地 Git 元数据；基线运行前 `git diff --exit-code` 无差异。

| 项 | 实测配置 / 版本 | 证据 |
|---|---|---|
| 构建 | Release；GNU C++ 14.2.0；目标 chipcae-solve/import/preview、sp4_step_fixtures；-j2 | configure-corrected-reference/、build/ |
| MFEM | CHIPCAE_ENABLE_MFEM=ON；MFEM 4.10.0；MFEM_USE_MPI/PETSC=ON | logs/dependency-versions.log；logs/cache-final.log |
| PETSc | 3.24.3；通过 MFEM 链接；CHIPCAE_ENABLE_PETSC=OFF 是独立发现开关，不能解读为实际无 PETSc | logs/dependencies.log；petscversion.h |
| hypre | 3.2.1；PETSC_HAVE_HYPRE=1；CHIPCAE_ENABLE_HYPRE=OFF，实际由 PETSc/MFEM 依赖带入 | MFEMTargets.cmake、petscvariables、HYPRE_config.h |
| MPI | CHIPCAE_ENABLE_MPI=ON；Open MPI 5.0.11；CHIPCAE_MPIEXEC=/workspace/tools/env/bin/mpiexec | logs/environment-initial.log；invocation.json |
| HDF5 | CHIPCAE_ENABLE_HDF5=ON；求解器链接 HDF5 1.14.6（serial）；h5py 3.16.0 链接 HDF5 2.0.0；NumPy 2.5.5 | logs/dependencies.log；logs/environment-initial.log |
| ECAD/OCCT | 均 ON；OCCT 7.6.3；CHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON；ODBPP_AVAILABLE=ON | logs/cache-final.log；build-release/import-assets/assembly-capabilities.json |
| 线程 / root | OMPI_ALLOW_RUN_AS_ROOT=1、OMPI_ALLOW_RUN_AS_ROOT_CONFIRM=1；OMP/OPENBLAS/MKL/BLIS/VECLIB/NUMEXPR 均设 1 | env.sh；每次 invocation.json |
| 运行库 | full-ctest-env.sh 后恢复 /workspace/tasks/shim 为 PATH 首项；OCCT lib 路径加入 LD_LIBRARY_PATH | env.sh；logs/dependencies.log（ldd） |

版本头文件及 MFEM 配置的实际摘录另存 `logs/dependency-versions.log`；表中依赖文件名指已安装依赖，完整位置由 cache-final.log 和 dependencies.log 确定。

资源门限在每次外层调用前读取 MemAvailable 和 1 分钟 load，要求 ≥4 GiB、≤6；等待与读数保存在 `logs/resource-gates.jsonl`，等待时间不计入 GNU time。运行中每 50 ms 检查子进程 RSS，超过 4096 MiB 则终止并记录。没有发生内存上限终止。np2 的 GNU time 最大 RSS 是被等待的子进程最大 footprint，**不是两个 rank 的内存之和**；这里仍包含 MPI 启动命令自身的开销。

本轮偏差：旧快照中的 66 个 events.bin/manifest.json 缺失，独立核验原样失败；其余 373 个文件与原 439 项快照相符（../logs/resume-20261215/）。为避免拼接基线，本轮保留旧目录，fetch 后在独立源码、新构建、新日志目录完整重测。首次配置引用的旧 PieceUnion 对照程序已不存在（configure/）；改用仍在的 d74566d6 构建与对应 SHA 后配置成功（configure-corrected-reference/）。该参数只满足无关测试配置门，不参与基准测量，未运行 PieceUnion 测试。

### 未修改 main 的 CTest 基线（实测）

原始枚举输出（`baseline/listing/stdout.log`；脚本断言名称集合恰好为三项）：

```text
Test project /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/build-release
  Test #461: realcase_real_case_assembly
  Test #462: realcase_real_case_thermal
  Test #464: realcase_real_case_warpage

Total Tests: 3
```

| 测试 | 实际结果 | CTest 墙钟 | 证据 |
|---|---|---|---|
| realcase_real_case_thermal | Passed | 7.29 s | baseline/thermal-warpage/stdout.log |
| realcase_real_case_warpage | Passed | 12.84 s | baseline/thermal-warpage/stdout.log |
| realcase_real_case_assembly | Passed | 26.08 s | baseline/assembly/stdout.log |

各组退出状态见 baseline/*/invocation.json；所有 stdout/stderr 保留，未改变断言、TIMEOUT 或 SKIP。三个规定 Python 入口随后直接在同一 main 源码上执行：

| 入口 | 退出码 | 外层墙钟 | 证据 |
|---|---|---|---|
| test_real_case_thermal.py | 0 | 7.319 s | entrypoints/thermal/ |
| test_real_case_warpage.py | 0 | 12.854 s | entrypoints/warpage/ |
| test_real_case_assembly.py | 0 | 24.909 s | entrypoints/assembly/ |

三个 Python 入口的实际退出状态以上表及其原始日志为准，失败保持失败。本轮 assembly 参数函数已显式选择 gamg（G），因此其既有 CTest/Python 入口 Passed 是 G 设置结果；thermal/warpage 入口仍是 J。不能将该 assembly 基线写成 J 通过。冻结原始 assembly 输入也为 G，再按 brief 仅修改 linear 得到规定的 J/D/G。变体生成时原有原输入必须为 J 的假设先断言失败，核对上游显式 G 后改为逐夹具精确断言；保留 preflight-variants/，没有任何基准调用被重复或漏掉。

W5 限制（实测）：warpage 驱动记录 checks.W5=PROVISIONAL；FVM warpage_pv=1.325821660800825e-06，FEM=7.270602011228452e-06，相对差=0.8176462335920361，主网格 4×4×5，两者方向符号均为 +1。出处：generation/warpage/20261215_a70dd6f/warpage/run_record.json 的 diagnostic_fem_comparison。CTest/Python 退出 0 不代表 W5 精度达标，既有精度缺口仍归 solve-elastic-accuracy，未改其门值或检查。

本轮 box 初始缺少 /usr/bin/time；首次启动在求解器运行前 FileNotFoundError，完整记录在 preflight-time/，不计入 27 次。安装 Debian time 1.9-0.2 后才执行矩阵（logs/install-time.log）。未向产品增加依赖。

### scratch 补丁、输入与比较口径

本轮固定 main 已包含已有材料 id 不重复追加和 region-only 层材料读取两处修复；直接使用无修改的 main。没有套用 scratch 补丁；基线和测量结束源码 git diff 均为空。

用 thermal_params（warpage 共用）和 assembly_params 生成 params，再调用原驱动 `--out-root` 留存完整 inputs。每个夹具只冻结一份到 `frozen/<fixture>/`，包括所有引用文件及 profile_r1/r2；其 SHA-256、原 params/case 和生成 record 路径在 `input-inventory.json`。变体在 `variants/<fixture>/{J,D,G}/`。三者删掉 solver.linear 后的解析对象相同；所有非 case 文件 hash 相同；J/G 除 preconditioner 外完全相同，rtol 都精确为 1e-12；所有变体不写 max_iter。基准后再次核对 hash，没有输入被运行修改。

J=`{"preconditioner":"jacobi","rtol":1e-12}`；D=删除 solver.linear；G=`{"preconditioner":"gamg","rtol":1e-12}`。**读码结论**：D 使用产品默认 rtol=1e-8、max_iter=500、FVM gamg；J/G 使用 rtol=1e-12、max_iter=500。因此 D 与 J/G 的比较同时改变了预条件子选择和容差，无法把差异单独归因于 AMG。thermal 的 gamg 请求可实际映射到 hypre，实际 PC 只以 FVM_LINEAR 事件为据。

## 命令清单

左栏是 Linux box 的实际执行记录；右栏是已配置好构建/依赖后的平台中性模板。模板中的大写占位符由复现者替换。完整每次 argv、有效数值环境、cwd、退出码、stdout/stderr/time/events/manifest 路径保存在各 invocation.json；脚本仅在 S，不入库。

| box 实测命令 | 复现模板 |
|---|---|
| `git fetch origin`；`git rev-parse origin/main`；`git archive a70dd6fdf1021d86828d85f33d2589d23cf7913a \| tar -x -C /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/source` | `ctest --test-dir BUILD -N -R "^(realcase_real_case_thermal\|realcase_real_case_warpage\|realcase_real_case_assembly)$"` |
| `free -g`；`cat /proc/loadavg`；`source /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/env.sh` | `ctest --test-dir BUILD -R "^(realcase_real_case_thermal\|realcase_real_case_warpage)$" --output-on-failure -j1` |
| `cmake -S "$BENCH_SOURCE" -B "$BENCH_BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release` 及下列配置参数 | `ctest --test-dir BUILD -R "^realcase_real_case_assembly$" --output-on-failure -j1` |
| `cmake --build "$BENCH_BUILD" --target chipcae-solve chipcae-import chipcae-preview sp4_step_fixtures -j2` | `python3 tests/integration/real_case_e2e/test_real_case_thermal.py SOURCE` |
| `python3 "$BENCH_ROOT/harness.py" baseline`；`python3 "$BENCH_ROOT/harness.py" entrypoints` | `python3 tests/integration/real_case_e2e/test_real_case_warpage.py SOURCE` |
| `python3 "$BENCH_ROOT/harness.py" generate` | `python3 tests/integration/real_case_e2e/test_real_case_assembly.py SOURCE` |
| `python3 "$BENCH_ROOT/benchmark.py" variants`；`python3 "$BENCH_ROOT/benchmark.py" matrix` | `python3 tools/vv/real_case_e2e.py FIXTURE --params PARAMS --source-root SOURCE --out-root OUTPUT --np 1 2 --repeat 2` |
| `/usr/bin/time -v -o /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/bench/thermal/J/np1_r1/time.log /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/build-release/apps/chipcae-solve/chipcae-solve --case /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/variants/thermal/J/case.json --profile /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/variants/thermal/J/profile_r1.json --out /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/bench/thermal/J/np1_r1/out` | `chipcae-solve --case CASE --profile PROFILE_R1 --out OUTPUT` |
| `/usr/bin/time -v -o /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/bench/thermal/J/np2_r1/time.log /workspace/tools/env/bin/mpiexec -n 2 /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/build-release/apps/chipcae-solve/chipcae-solve --case /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/variants/thermal/J/case.json --profile /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/variants/thermal/J/profile_r2.json --out /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/bench/thermal/J/np2_r1/out` | `mpiexec -n 2 chipcae-solve --case CASE --profile PROFILE_R2 --out OUTPUT` |
| `python3 "$BENCH_ROOT/benchmark.py" compare`；`python3 "$BENCH_ROOT/benchmark.py" diagnostics`；`python3 "$BENCH_ROOT/collect_dofs.py"` | `python3 COMPARISON_SCRIPT` |

以下是 box 实测 argv 的原样展开样例（没有省略参数）；27 次各自的完整命令仍以 invocation.json 为准：

```sh
ctest --test-dir /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/build-release -N -R '^(realcase_real_case_thermal|realcase_real_case_warpage|realcase_real_case_assembly)$'
ctest --test-dir /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/build-release -R '^(realcase_real_case_thermal|realcase_real_case_warpage)$' --output-on-failure -j1
ctest --test-dir /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/build-release -R '^realcase_real_case_assembly$' --output-on-failure -j1
python3 /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/source/tools/vv/real_case_e2e.py thermal --params /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/fixtures/thermal/params.json --source-root /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/source --out-root /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/generation/thermal --np 1 2 --repeat 2
/usr/bin/time -v -o /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/bench/thermal/J/np1_r1/time.log /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/build-release/apps/chipcae-solve/chipcae-solve --case /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/variants/thermal/J/case.json --profile /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/variants/thermal/J/profile_r1.json --out /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/bench/thermal/J/np1_r1/out
/usr/bin/time -v -o /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/bench/thermal/J/np2_r1/time.log /workspace/tools/env/bin/mpiexec -n 2 /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/build-release/apps/chipcae-solve/chipcae-solve --case /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/variants/thermal/J/case.json --profile /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/variants/thermal/J/profile_r2.json --out /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/resume-20261215/bench/thermal/J/np2_r1/out
```

实际配置依赖参数如下；PieceUnion 参数仅满足既有配置门，不是本基准测量对象。两次配置与所有构建输出分别保留在 configure*/ 与 build/。

```sh
-DCMAKE_PREFIX_PATH="/workspace/deps/jsoncons;/workspace/deps/istepcli-occt76/usr;/workspace/deps/ctecontract-hdf5;/workspace/tools/env"
-DMFEM_DIR=/workspace/deps-petsc-3.24.3/mfem/lib/cmake/mfem
-DCHIPCAE_BUILD_GUI=OFF -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_MPI=ON
-DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_OCCT=ON
-DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON
-DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE=/workspace/vv-realcase-fvm-amg-convergence-bench-scratch/build-release/apps/chipcae-solve/chipcae-solve
-DCHIPCAE_REGION_UNION_COMPARISON_BASE=d74566d60b8184e2a3ec2de7277168ecd3cb2734
```

## 三张夹具汇总表（实测）

共 27 次，键为 (fixture, setting, ranks, repeat)，覆盖断言通过；顺序为每个 fixture/setting 连续 np1 r1、np1 r2，再 np2 r1。基线、入口、输入保留和诊断均不计入 27 次。`rows.json` 为完整机器可读结果，`amg-failures.json` 保留所有 D/G reason<0 的原始行。

每个场的指标顺序是 **实际 PC / fallback；reason；迭代数（事件 / stderr）；事件 final_residual；stderr true_residual / norm_type；stderr physical residual；DoFs**。事件原字段为 residual，按驱动口径映射为 final_residual；不与 stderr 残差互相代替或换算。没有输出的指标逐项写“日志未提供”。成功事件不含数值 KSP reason；失败场通常没有 FVM_LINEAR，不能用输入请求冒充实际 PC。fallback=未见事件只表示未观察到回退日志。

DoFs 来自生成驱动记录，或完整成功的 J/G 输出经原 `_collect_primary` 收集（`dofs-sources.json`）。仅在去除 linear 后输入相同的夹具间复用；未在 D/失败输出上调用假定 linear 存在的 collector，未由 cut 导出多面体反推合并未知数。

### thermal

| 设置 / rank / 重复 | 退出 / 状态 | thermal 指标组 | elastic 指标组 | 墙钟 / 最大 RSS KiB | 原始证据目录（S 下） |
|---|---|---|---|---|---|
| J / np1 / r1 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=141/日志未提供<br>event=7.807843934330003e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=326/日志未提供<br>event=7.781896125292546e-11<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.57 / 38344 | `bench/thermal/J/np1_r1/` |
| J / np1 / r2 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=141/日志未提供<br>event=7.807843934330003e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=326/日志未提供<br>event=7.781896125292546e-11<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.56 / 38696 | `bench/thermal/J/np1_r2/` |
| J / np2 / r1 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=142/日志未提供<br>event=8.189633328084437e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=325/日志未提供<br>event=1.685121580346825e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.60 / 39852 | `bench/thermal/J/np2_r1/` |
| D / np1 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6475492009078044e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23857e-06；DoFs=240 | 0:01.58 / 39628 | `bench/thermal/D/np1_r1/` |
| D / np1 / r2 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6475492009078044e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23857e-06；DoFs=240 | 0:01.59 / 39924 | `bench/thermal/D/np1_r2/` |
| D / np2 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6926757641858695e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | gamg / 未见事件<br>reason=日志未提供；its=490/日志未提供<br>event=3.891960111968637e-06<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.65 / 44212 | `bench/thermal/D/np2_r1/` |
| G / np1 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=6.180740068644167e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23837e-06；DoFs=240 | 0:01.57 / 40020 | `bench/thermal/G/np1_r1/` |
| G / np1 / r2 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=6.180740068644167e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23837e-06；DoFs=240 | 0:01.60 / 40112 | `bench/thermal/G/np1_r2/` |
| G / np2 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=5.006902791541211e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=2.8553e-06；DoFs=240 | 0:01.59 / 40920 | `bench/thermal/G/np2_r1/` |

### warpage

| 设置 / rank / 重复 | 退出 / 状态 | thermal 指标组 | elastic 指标组 | 墙钟 / 最大 RSS KiB | 原始证据目录（S 下） |
|---|---|---|---|---|---|
| J / np1 / r1 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=141/日志未提供<br>event=7.807843934330003e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=326/日志未提供<br>event=7.781896125292546e-11<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.55 / 38904 | `bench/warpage/J/np1_r1/` |
| J / np1 / r2 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=141/日志未提供<br>event=7.807843934330003e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=326/日志未提供<br>event=7.781896125292546e-11<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.59 / 38908 | `bench/warpage/J/np1_r2/` |
| J / np2 / r1 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=142/日志未提供<br>event=8.189633328084437e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=325/日志未提供<br>event=1.685121580346825e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.62 / 40072 | `bench/warpage/J/np2_r1/` |
| D / np1 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6475492009078044e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23857e-06；DoFs=240 | 0:01.57 / 40384 | `bench/warpage/D/np1_r1/` |
| D / np1 / r2 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6475492009078044e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23857e-06；DoFs=240 | 0:01.63 / 40504 | `bench/warpage/D/np1_r2/` |
| D / np2 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6926757641858695e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | gamg / 未见事件<br>reason=日志未提供；its=490/日志未提供<br>event=3.891960111968637e-06<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.63 / 44492 | `bench/warpage/D/np2_r1/` |
| G / np1 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=6.180740068644167e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23837e-06；DoFs=240 | 0:01.57 / 40408 | `bench/warpage/G/np1_r1/` |
| G / np1 / r2 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=6.180740068644167e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23837e-06；DoFs=240 | 0:01.58 / 39900 | `bench/warpage/G/np1_r2/` |
| G / np2 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=5.006902791541211e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=2.8553e-06；DoFs=240 | 0:01.84 / 40716 | `bench/warpage/G/np2_r1/` |

### assembly

| 设置 / rank / 重复 | 退出 / 状态 | thermal 指标组 | elastic 指标组 | 墙钟 / 最大 RSS KiB | 原始证据目录（S 下） |
|---|---|---|---|---|---|
| J / np1 / r1 | 1 / 不收敛 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=3.4215820264494812e-06 / norm=unpreconditioned<br>physical=日志未提供；DoFs=10432 | 日志未提供 / 未见事件<br>reason=日志未提供；its=日志未提供/日志未提供<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:01.79 / 90288 | `bench/assembly/J/np1_r1/` |
| J / np1 / r2 | 1 / 不收敛 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=3.4215820264494812e-06 / norm=unpreconditioned<br>physical=日志未提供；DoFs=10432 | 日志未提供 / 未见事件<br>reason=日志未提供；its=日志未提供/日志未提供<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:01.79 / 89856 | `bench/assembly/J/np1_r2/` |
| J / np2 / r1 | 1 / 不收敛 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=3.4215869741224492e-06 / norm=unpreconditioned<br>physical=日志未提供；DoFs=10432 | 日志未提供 / 未见事件<br>reason=日志未提供；its=日志未提供/日志未提供<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:01.77 / 79780 | `bench/assembly/J/np2_r1/` |
| D / np1 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=9.757858958729046e-09<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=54/日志未提供<br>event=5.9154048714698016e-08<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:05.22 / 253716 | `bench/assembly/D/np1_r1/` |
| D / np1 / r2 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=9.757858958729046e-09<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=54/日志未提供<br>event=5.9154048714698016e-08<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:05.56 / 254024 | `bench/assembly/D/np1_r2/` |
| D / np2 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=11/日志未提供<br>event=2.455745380853402e-09<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=55/日志未提供<br>event=6.38140400235952e-08<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:05.97 / 224376 | `bench/assembly/D/np2_r1/` |
| G / np1 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=15/日志未提供<br>event=7.177361605745808e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=89/日志未提供<br>event=6.1515329762260285e-12<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:06.09 / 253320 | `bench/assembly/G/np1_r1/` |
| G / np1 / r2 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=15/日志未提供<br>event=7.177361605745808e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=89/日志未提供<br>event=6.1515329762260285e-12<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:05.86 / 252956 | `bench/assembly/G/np1_r2/` |
| G / np2 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=16/日志未提供<br>event=4.0844024414772485e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=90/日志未提供<br>event=6.412581373712129e-12<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:05.36 / 224324 | `bench/assembly/G/np2_r1/` |

每个证据目录含 invocation.json、stdout.log、stderr.log、time.log、events.json；输出为 out/events.bin 和（若完成）out/manifest.json 及其 steps[0].file。缺失 manifest 是不可用，不代表相同或通过。

非收敛之外的非零退出：未观察到。

## AMG 失败格清单（实测）

以下逐条来自 D/G stderr；np2 若输出多个 rank 的失败行，全部保留，未有 rank 标识时不猜测归属。脚本独立扫描全部 D/G 的 reason<0 行并与清单逐条比较（含重复次数），没有遗漏。

- `thermal/D/np1_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23857e-06 KSP failure reason=-3 iterations=500 physical residual=5.23857e-06
  ```

- `thermal/D/np1_r2`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23857e-06 KSP failure reason=-3 iterations=500 physical residual=5.23857e-06
  ```

- `thermal/G/np1_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23837e-06 KSP failure reason=-3 iterations=500 physical residual=5.23837e-06
  ```

- `thermal/G/np1_r2`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23837e-06 KSP failure reason=-3 iterations=500 physical residual=5.23837e-06
  ```

- `thermal/G/np2_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=2.8553e-06 KSP failure reason=-3 iterations=500 physical residual=2.8553e-06
  ```

- `warpage/D/np1_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23857e-06 KSP failure reason=-3 iterations=500 physical residual=5.23857e-06
  ```

- `warpage/D/np1_r2`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23857e-06 KSP failure reason=-3 iterations=500 physical residual=5.23857e-06
  ```

- `warpage/G/np1_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23837e-06 KSP failure reason=-3 iterations=500 physical residual=5.23837e-06
  ```

- `warpage/G/np1_r2`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23837e-06 KSP failure reason=-3 iterations=500 physical residual=5.23837e-06
  ```

- `warpage/G/np2_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=2.8553e-06 KSP failure reason=-3 iterations=500 physical residual=2.8553e-06
  ```

## 逐位一致结果（实测）

直接用 h5py/NumPy 比较 np1 r1/r2；先比 manifest 的 steps[0]["file"]，再比全部 dataset 路径、shape、dtype，最后逐个 numpy.array_equal 比 VTKHDF/*/PointData/{T,U}。这是直接比较，**不是 C7 判定**。完整结果在 repeat-comparison.json 和 evidence-audit.json；空数组标为“不可用（空数组）”，不提供有效的一致性证据。max|Δ| 仅是非空数组的最大绝对差，未更换容差。

| 夹具 / 设置 | manifest 文件名 / datasets 元数据 | T、U 直接比较 |
|---|---|---|
| thermal / J | ['out/step-0.vtkhdf', 'out/step-0.vtkhdf']；路径=True；shape/dtype=True | 一致<br>VTKHDF/cut/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/cut/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/eb_surface/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/eb_surface/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/hex/PointData/T: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/hex/PointData/U: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/particles/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/particles/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供 |
| thermal / D | 不可用：缺少输出 | 不可用<br>不可用 |
| thermal / G | 不可用：缺少输出 | 不可用<br>不可用 |
| warpage / J | ['out/step-0.vtkhdf', 'out/step-0.vtkhdf']；路径=True；shape/dtype=True | 一致<br>VTKHDF/cut/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/cut/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/eb_surface/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/eb_surface/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/hex/PointData/T: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/hex/PointData/U: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/particles/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/particles/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供 |
| warpage / D | 不可用：缺少输出 | 不可用<br>不可用 |
| warpage / G | 不可用：缺少输出 | 不可用<br>不可用 |
| assembly / J | 不可用：缺少输出 | 不可用<br>不可用 |
| assembly / D | ['out/step-0.vtkhdf', 'out/step-0.vtkhdf']；路径=True；shape/dtype=True | 一致<br>VTKHDF/cut/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/cut/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/eb_surface/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/eb_surface/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/hex/PointData/T: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/hex/PointData/U: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/particles/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/particles/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供 |
| assembly / G | ['out/step-0.vtkhdf', 'out/step-0.vtkhdf']；路径=True；shape/dtype=True | 一致<br>VTKHDF/cut/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/cut/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/eb_surface/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/eb_surface/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/hex/PointData/T: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/hex/PointData/U: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/particles/PointData/T: 不可用（空数组），max&#124;Δ&#124;=日志未提供<br>VTKHDF/particles/PointData/U: 不可用（空数组），max&#124;Δ&#124;=日志未提供 |

## 对照实验结果

每项都是**对照实验，非修复**。对 D 中观察到失败的场，按 fixture/ranks（np1 不重复同一个诊断）分别运行 monitor/reason、5000 预算、view 三种实验；未把这些结果加入 27 次基准。PETSC_OPTIONS 在基准中未设置，诊断每次只设置下表原文。原始 stdout/stderr/time/events/argv 均保存在 diagnostics/。

| 夹具 / rank / 场 / 实验 | PETSC_OPTIONS 原文 | 实测效果 / 退出 | 证据（S 下） |
|---|---|---|---|
| 对照实验，非修复：thermal/np1/elastic/monitor | `-fvm_elastic_ksp_monitor_true_residual -fvm_elastic_ksp_converged_reason` | monitor=观察到；reason 输出=观察到；exit=1 | `diagnostics/thermal/np1/elastic/monitor/` |
| 对照实验，非修复：thermal/np1/elastic/budget | `-fvm_elastic_ksp_max_it 5000` | iterations=500；reason=-3；exit=1 | `diagnostics/thermal/np1/elastic/budget/` |
| 对照实验，非修复：thermal/np1/elastic/view | `-fvm_elastic_ksp_view` | KSP view=观察到；外层 FGMRES / shell Ritz + GAMG；外层矩阵 near null space=观察到挂载；内部 GAMG 层数/平滑器/近零空间配置详情：日志未提供；exit=1 | `diagnostics/thermal/np1/elastic/view/` |
| 对照实验，非修复：warpage/np1/elastic/monitor | `-fvm_elastic_ksp_monitor_true_residual -fvm_elastic_ksp_converged_reason` | monitor=观察到；reason 输出=观察到；exit=1 | `diagnostics/warpage/np1/elastic/monitor/` |
| 对照实验，非修复：warpage/np1/elastic/budget | `-fvm_elastic_ksp_max_it 5000` | iterations=500；reason=-3；exit=1 | `diagnostics/warpage/np1/elastic/budget/` |
| 对照实验，非修复：warpage/np1/elastic/view | `-fvm_elastic_ksp_view` | KSP view=观察到；外层 FGMRES / shell Ritz + GAMG；外层矩阵 near null space=观察到挂载；内部 GAMG 层数/平滑器/近零空间配置详情：日志未提供；exit=1 | `diagnostics/warpage/np1/elastic/view/` |

thermal：本轮 D 未观察到负 reason，三项对照实验未触发；实际未传入 PETSC_OPTIONS，monitor/reason、5000、view 的效果均未观察到。
本轮对照实验是否执行及其效果以上表为准；没有对应 D 负 reason 的场不触发诊断。未执行场实际未传入 PETSC_OPTIONS，三项效果均为未观察到。对 thermal 与 elastic 分别判断，不能由一场推断另一场。

实测：两夹具的 elastic monitor 均输出 0–500 步及 DIVERGED_ITS。thermal 的 monitor true resid norm 从 4.142849964761e+01 到 5.238570172476e-06，末值 ||r(i)||/||b||=1.322053582353e-08；该口径不与基准 physical residual 互换。预算实验仍为 500 步，未观察到 5000 生效；view 为 FGMRES、right preconditioning、UNPRECONDITIONED、240×240、relative=1e-8，外层矩阵挂有 null space 和 near null space，内部 GAMG 层级细节未提供。

读码结论：elastic 选项白名单允许上述诊断，refinement 循环按 p.max_iter-its 重设预算；thermal 从 KSPGetTolerances 读取配置。是否生效仅以上表实测为据；不修改代码绕过。出处：source/solvers/fvm/elastic/src/elastic.cpp（validate_elastic_options、KSPSetFromOptions、refinement），source/solvers/fvm/src/thermal.cpp（配置 tolerances）。

## 与引用数字的并排对比

| 来源 / 性质 | 夹具、设置、rank | 数字与口径 |
|---|---|---|
| 12-05 M3，引用，未复测 | assembly；Jacobi 对 hypre/gamg | 热 Jacobi 781–783 步、hypre 15 步；力 Jacobi 1044 步、gamg 约 102 步。出处：handoff/rulings/solve-realcase-fvm-thermal-converge.md；同文件还记载诊断预算 5000，不能与本卡 500 步预算当作等价实验。 |
| amg-default 实施日志，引用，未复测 | thermal/warpage 默认 AMG；np1/np2；基线 520c9b5b | 力场 reason=-3、500 步，physical residual np1=5.23853e-06、np2=2.85596e-06。出处：/workspace/tasks/logs/solve-ls-realcase-e2e-amg-default-last.md。 |
| vv 12-12 探针，引用，未复测 | assembly J / G | J 热 500 步 reason=-3，true_residual=2.2658280299781706e-05；G 端到端 exit=0。出处：brief 引用 /workspace/vv-card-1212/probe-assembly*.log。 |
| 本卡，实测 | thermal / J | np1 exit=0，thermal: its=141, event=7.807843934330003e-13, true=日志未提供, physical=日志未提供；elastic: its=326, event=7.781896125292546e-11, true=日志未提供, physical=日志未提供<br>np2 exit=0，thermal: its=142, event=8.189633328084437e-13, true=日志未提供, physical=日志未提供；elastic: its=325, event=1.685121580346825e-10, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | thermal / D | np1 exit=1，thermal: its=7, event=3.6475492009078044e-10, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=5.23857e-06<br>np2 exit=0，thermal: its=7, event=3.6926757641858695e-10, true=日志未提供, physical=日志未提供；elastic: its=490, event=3.891960111968637e-06, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | thermal / G | np1 exit=1，thermal: its=10, event=6.180740068644167e-13, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=5.23837e-06<br>np2 exit=1，thermal: its=10, event=5.006902791541211e-13, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=2.8553e-06 |
| 本卡，实测 | warpage / J | np1 exit=0，thermal: its=141, event=7.807843934330003e-13, true=日志未提供, physical=日志未提供；elastic: its=326, event=7.781896125292546e-11, true=日志未提供, physical=日志未提供<br>np2 exit=0，thermal: its=142, event=8.189633328084437e-13, true=日志未提供, physical=日志未提供；elastic: its=325, event=1.685121580346825e-10, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | warpage / D | np1 exit=1，thermal: its=7, event=3.6475492009078044e-10, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=5.23857e-06<br>np2 exit=0，thermal: its=7, event=3.6926757641858695e-10, true=日志未提供, physical=日志未提供；elastic: its=490, event=3.891960111968637e-06, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | warpage / G | np1 exit=1，thermal: its=10, event=6.180740068644167e-13, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=5.23837e-06<br>np2 exit=1，thermal: its=10, event=5.006902791541211e-13, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=2.8553e-06 |
| 本卡，实测 | assembly / J | np1 exit=1，thermal: its=500, event=日志未提供, true=3.4215820264494812e-06, physical=日志未提供；elastic: its=日志未提供, event=日志未提供, true=日志未提供, physical=日志未提供<br>np2 exit=1，thermal: its=500, event=日志未提供, true=3.4215869741224492e-06, physical=日志未提供；elastic: its=日志未提供, event=日志未提供, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | assembly / D | np1 exit=0，thermal: its=10, event=9.757858958729046e-09, true=日志未提供, physical=日志未提供；elastic: its=54, event=5.9154048714698016e-08, true=日志未提供, physical=日志未提供<br>np2 exit=0，thermal: its=11, event=2.455745380853402e-09, true=日志未提供, physical=日志未提供；elastic: its=55, event=6.38140400235952e-08, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | assembly / G | np1 exit=0，thermal: its=15, event=7.177361605745808e-13, true=日志未提供, physical=日志未提供；elastic: its=89, event=6.1515329762260285e-12, true=日志未提供, physical=日志未提供<br>np2 exit=0，thermal: its=16, event=4.0844024414772485e-13, true=日志未提供, physical=日志未提供；elastic: its=90, event=6.412581373712129e-12, true=日志未提供, physical=日志未提供 |

历史数字与本卡残差定义、容差、预算、依赖和固定源码版本未全部一致；只并列事实，不宣称 residual/event residual/true_residual/physical residual 等价，不把绝对残差换算为相对残差，也不据此证明前向误差或既有 C7/C8。

12-05 的 Jacobi 781–783 / 1044 步超过本卡未改变的 500 步预算，不能复现那些完整收敛步数。上表逐项并列本轮与引用的步数、状态及各自残差；D/G 有效 rtol 不同，不把差异单独归因于 AMG、进程数或源码中某一处改动。

与引用逐项比较：本轮 assembly G 热场 np1=15 步与 12-05 的 15 一致，np2=16；力场 89/90 步与历史约 102 不同。assembly J 的 true_residual≈3.42e-06 与 vv 探针 2.2658280299781706e-05 不同，G exit=0 相同。thermal/warpage G 仍为 500 步 reason=-3，但 physical residual np1=5.23837e-06、np2=2.8553e-06，与 amg-default 引用的 5.23853e-06 / 2.85596e-06 不同；D 则 np1=5.23857e-06、np2 490 步完成，与该引用也不完全一致。不以近似数字推断同一根因。

### 夹具实际输出与材料对照（实测）

下表从完成的输出 manifest 和 CellData/material_id、FieldData/material_names 读取，材料性质仅引用对应冻结的示意材料输入；不是对真实物性的认证。证据：fixture-characterization.json。

| 夹具 | 实际 manifest 网格 | 实际落入输出的材料 / 输入参数 |
|---|---|---|
| thermal | {'nx0': 4, 'ny0': 4, 'L': 0, 'padded_cells': 0, 'void_cells': 0, 'nz': 5, 'mesh_sha256': '7672298e3c5b75c6557d348d4ff2724efda6b97aed8fd30b5acbc3d143c5ae6f'} | fr4_eq: conductivity=0.3 W/(m·K), E=[25000000000.0] Pa |
| warpage | {'nx0': 4, 'ny0': 4, 'L': 0, 'padded_cells': 0, 'void_cells': 0, 'nz': 5, 'mesh_sha256': '7672298e3c5b75c6557d348d4ff2724efda6b97aed8fd30b5acbc3d143c5ae6f'} | fr4_eq: conductivity=0.3 W/(m·K), E=[25000000000.0] Pa |
| assembly | {'nx0': 20, 'ny0': 10, 'L': 2, 'padded_cells': 0, 'void_cells': 5568, 'nz': 5, 'mesh_sha256': 'bbb394ee58b82e93fbb1307e2cc370f21f9ef4f2407a1280a06bac59f0f453f2'} | copper: conductivity=394 W/(m·K), E=[127000000000] Pa<br>fr4_eq: conductivity=3.1 W/(m·K), E=[25000000000.0] Pa |

#### assembly 请求网格与实际网格的核对（2026-12-15 review 复核）

**结论：27 次基准均使用规定测试生成的合成夹具；其中九次 assembly 的输入请求始终为 nx=4、ny=4、levels=0。实际 assembly 最细平面网格为 80×40，manifest 的 nx0=20、ny0=10 是粗层尺寸，L=2 是自动选择结果。** 这里的“4×4”描述输入请求；本报告的 assembly 数字对应实际 80×40×5 背景网格。

读码结论（均针对固定测量源码 a70dd6f）：`test_real_case_assembly.py:12–47` 的 `assembly_params` 生成 board_2layer.xml、铜 lid/stiffener 和上述 mesh；`tools/vv/real_case_e2e.py:_case` 原样复制 mesh；`apps/chipcae-solve/src/case_loader.cpp:342–355` 将 nx/ny/levels 传给 GridOptions。`mesh/background/src/tensor_grid.cpp:394–455` 先加入各 region 的 box 边界，再按最短特征区间和请求 nx/ny 细分；请求值并非最终整板单元数。冻结 stack 的 x/y 最短特征区间均约 0.0005 m，除以 4 得约 0.000125 m 间距，0.01×0.005 m 板对应 80×40。`GridOptions::levels=0` 表示自动选择（`mesh/background/include/chipcae/mesh/background/tensor_grid.hpp`）；`tensor_grid.cpp:587–616` 选 L 并将最细尺寸除以 2^L 得 nx0/ny0。该装配自动选 L=2，因此粗层为 20×10、层数为 3；`apps/chipcae-solve/src/fvm_pipeline.cpp:474–476` 写出的 L 为层数减一。

实测证据链：`fixtures/assembly/params.json` → `generation/assembly/20261215_a70dd6f/assembly/inputs/` → `frozen/assembly/` → `variants/assembly/{J,D,G}/` → 九份 `bench/assembly/{J,D,G}/{np1_r1,np1_r2,np2_r1}/invocation.json` 的 `--case`、`--profile`、`--out`。复核逐文件确认生成输入、冻结输入与变体的所有非 case 文件 SHA-256 相同，case 仅 linear 不同；冻结的 `dependencies/board.xml` 与固定源码的 board_2layer.xml 相同，lid/stiffener STEP 与 assembly_params 生成文件相同。仅比较 case hash 不足以识别夹具，因为各夹具 case 都通过相对路径引用 stack/materials，必须同时核对这些引用文件。

| assembly 输入 | 实测 SHA-256（九次调用均核对） |
|---|---|
| J / case.json | `11db92e38914a76cb67be75ee4b1e5a119b0c36a657b36f30dee0a0759afadbd` |
| D / case.json | `3920b46cefce8f4c9dac15233ce76f087606f6c0726d2e51215169ae2aa648ca` |
| G / case.json | `99013037bf4c9cf05b50073feb0cc676139e3ca8d03de10de2496036c144a31c` |
| stack.json（含 lid/stiffener regions） | `5db7e24d76d75a725b2d1677f70eb85b6a4e27bf5d4e2ef53a252c97c61cabf7` |
| stack.polyset | `91a27a8af1912499ca7c8bb63de006b3bf52c6b30e4174d1440168d9ba13d450` |
| dependencies/board.xml | `da058630423f24f39835ed39dc383294b6d0a5d22e68c5015ac6946e763c3518` |

九次 assembly stderr（包括三次 J 不收敛调用）均记录 `levels=auto(L=2, rule=1)` 与 `run_config levels=3 n0=20x10 ... coarse=200`，np 字段分别对应 1/2。九份 manifest 的 nx0/ny0/L/nz、padded_cells=0、void_cells=5568 和 mesh_sha256 均与上表一致；即使 J 没有完整场输出，网格元数据仍已写出。背景单元数 80×40×5=16000，扣除 5568 个 void 后为 10432，对应 thermal DoFs=10432、elastic DoFs=31296，与生成记录相符。

本次只读脚本 `python3 S/review-mesh/audit_mesh.py` 退出 0；逐次核对完整 27 唯一键、原 params 到生成 case、冻结文件 hash、实际 argv、stderr 网格配置和 manifest，结果在 `review-mesh/mesh-audit.json`：thermal/warpage/assembly 各九次，assembly 九份 manifest 和九组 stderr 全部相符。thermal/warpage 的实际 nx0=4、ny0=4、L=0 也逐次核对。该复核解释了请求与输出的差异，未替换输入、重新计量或改变原 27 次收敛结果。

Review 验证仍使用上述 Release 构建（本分支相对固定测量 SHA 只有本 README 差异，导出源码工作树干净）。`cmake --build "$BENCH_BUILD" --target chipcae-solve chipcae-import chipcae-preview sp4_step_fixtures -j2` 退出 0；related-tests.sh 本卡未找到关联测试，因此按 brief 只复跑三个既有 E2E：`ctest --test-dir "$BENCH_BUILD" -R '^(realcase_real_case_thermal|realcase_real_case_warpage|realcase_real_case_assembly)$' --output-on-failure -j1` 为 3/3 Passed，assembly/thermal/warpage 分别 22.90/7.28/12.51 s（`review-mesh/ctest/`）。`verify.py` 和 `evidence_audit.py` 再次退出 0（`review-mesh/verify.log`、`review-mesh/evidence-audit.log`）。仅改本 README，clang-format 23.1.5 已核版本，无 C/C++ 文件可执行 -i / --dry-run --Werror；未运行完整 CTest。

thermal/warpage 的当前 4×4 粗网格输出只有 fr4_eq，虽然库中存在 cu，不能据库参数声称矩阵具有铜/FR4 的导热对比。assembly 在实际输出含 copper 与 fr4_eq 时，冻结参数的导热系数比为 394/3.1≈127.10，E 比为 127/25=5.08；两者材料分布与结构均不同。相同夹具内 J/D/G 的材料与约束完全相同；夹具之间的差异不能单独确立 AMG 失败根因。

## 未决问题与建议归属

以下为事实与归属，不提出放宽门、容差或提高预算的修法。

| 事实 | 归属 |
|---|---|
| W5 仍为 PROVISIONAL，独立 FEM 对照的板级翘曲相对差见上文；本卡的 KSP 与逐位比较不证明翘曲精度。 | M3 / solve-elastic-accuracy |
| 不收敛的 fixture/setting/rank/repeat 和场以 AMG 清单及三张表为准；J 的 assembly 热失败也保留。下游 elastic 未运行则不可判定。 | M3-LS |
| 同一夹具变体的网格、材料、载荷、3-2-1 约束及其余 case 字段相同，唯一可写位置是 linear；D 的有效 rtol 与 J/G 不同。 | M3-LS / vv |
| thermal：请求 mesh={'type': 'aligned_cartesian_cut', 'nx': 4, 'ny': 4, 'levels': 0, 'max_ratio': 100, 'min_elems_per_layer': 1}；DoFs thermal=80、elastic=240（generation/thermal/20261215_a70dd6f/thermal/run_record.json）；约束={'rigid': '3-2-1'}。输入 hash 在 input-inventory.json。 | vv / M3-LS |
| warpage：请求 mesh={'type': 'aligned_cartesian_cut', 'nx': 4, 'ny': 4, 'levels': 0, 'max_ratio': 100, 'min_elems_per_layer': 1}；DoFs thermal=80、elastic=240（generation/warpage/20261215_a70dd6f/warpage/run_record.json）；约束={'rigid': '3-2-1'}。输入 hash 在 input-inventory.json。 | vv / M3-LS |
| assembly：请求 mesh={'type': 'aligned_cartesian_cut', 'nx': 4, 'ny': 4, 'levels': 0, 'max_ratio': 100, 'min_elems_per_layer': 1}；region 特征细分后最细平面网格 80×40，自动层级 L=2、粗层 20×10，核对见上节；DoFs thermal=10432、elastic=31296（generation/assembly/20261215_a70dd6f/assembly/run_record.json）；约束={'rigid': '3-2-1'}。输入 hash 在 input-inventory.json。 | vv / M3-LS |
| thermal 与 warpage 使用相同 board_4layer.xml/map fixture；assembly 使用 board_2layer.xml 并加铜 lid/stiffener、fr4_eq/copper 材料库。示意材料只证明链路；不同夹具的材料空间分布不能视为相同矩阵。 | vv / M3-LS |
| 成功事件无正 KSP reason；失败场常无实际 PC 事件；cut 控制体未知数缺导出契约时 DoFs 不可获得。报告保持缺项，未添加接口补日志。 | M3-LS / IO |
| 两处 assembly 测试侧修复已在固定 main；本轮无 scratch 补丁，不修改现有测试。 | vv / INT |

执行偏差：没有可继承的新增 RED 测试，分支此前仅交付报告；本轮不新增或修改入库测试，不弱化原断言。旧原始输出缺失，改为新固定基线全组测量；首次配置对照路径失效，修复环境重配。没有修改任何入库产品、接口、schema、CMake、原测试、TIMEOUT、SKIP 或 C/C++ 文件；未运行完整 CTest，clang-format -i / --dry-run --Werror 无适用文件。

### 本轮完整性核验（2026-12-15）

python3 verify.py 与 python3 evidence_audit.py 均退出 0，原始输出分别在 logs/final-verify.log、logs/final-audit.log。27 唯一调用中 14 次退出 0、13 次不收敛、0 次其他失败；10 条 D/G 负 reason 原文全部覆盖；六次独立诊断均失败，未计为修复。最大 GNU time RSS=254024 KiB，未发生内存上限终止。

全部 27 个 events.bin 重新解码与保存事件/指标相同；39 个冻结输入文件 SHA-256 与测量前清单相同；三变体规定 linear、其他 case 字段和所有引用文件相同。四组非空 T/U 比较一致，八个非空数据集 array_equal=True、max|Δ|=0；五组不可用，24 个空数据集不计为有效一致证据。证据脚本未新增入库测试或数值门。

核验时本地 origin/main 已推进至 c2b815f81b8d8ff4c5758e3f1e87347f5a3abcbf；本轮测量仍全部固定于开工 fetch 的 a70dd6fdf1021d86828d85f33d2589d23cf7913a，未混用后续源码。新原始证据文件的 SHA-256 清单为 evidence-files.sha256，构建程序摘要为 binaries.sha256；核心输入、日志、事件与 VTKHDF 另打包 evidence-bundle.tar.gz，包摘要在 evidence-bundle.sha256，均只留 box。

最终静态核对：分支相对 origin/main 的三点 diff 仅本 README；所有 scratch 文件在仓库之外。git diff --check 通过；27 唯一键、输入不变、AMG 失败行完整性、np1 文件/数组比较均由 scratch 脚本复核。构建与测试只用 shim PATH 上的普通 cmake/ctest 名称，构建 -j2；没有 push。

① 没有修改任何入库门值、期望、rtol 数值或 max_iter。27 次基准严格保留规定的 J/G rtol=1e-12、D 产品默认 rtol=1e-8、预算 500；只有 D 负 reason 触发时，才允许在单独标明“对照实验，非修复”的 PETSC_OPTIONS 中尝试预算 5000；实际执行与效果以上文为准，未改变基准设置，未作为修复。

② 没有把任何 SKIP 或失败格写成通过；缺失日志和下游结果写“日志未提供”，缺失输出的重复比较写“不可用”。
