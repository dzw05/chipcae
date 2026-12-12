# 合成真实板夹具 FVM AMG 收敛基准

## 基线与环境

本报告只测既有合成夹具（data_class=synthetic），未使用真实算例。**实测**基线是开工 `git fetch origin` 后固定的 `d74566d60b8184e2a3ec2de7277168ecd3cb2734`；任务分支起点为 `636e7276b311b3ba00b2ec24b05d8544808e25c3`。执行日期 2026-12-12（Asia/Shanghai），Linux box。唯一入库产物为本文件。

所有下列相对证据路径均相对于 box 草稿根 `S=/workspace/vv-realcase-fvm-amg-convergence-bench-scratch/`，不随仓库发布。源码是 main 的 `git archive` 导出 `S/source`，新建 Release 构建为 `S/build-release`，未复用旧二进制或构建缓存。仅参考旧构建的依赖位置。为让既有驱动的 C10 获得真实提交号，给导出树补了指向该固定 SHA 的本地 Git 元数据；基线运行前 `git diff --exit-code` 无差异。

| 项 | 实测配置 / 版本 | 证据 |
|---|---|---|
| 构建 | Release；GNU C++ 14.2.0；目标 chipcae-solve/import/preview、sp4_step_fixtures；-j2 | logs/configure*.log、logs/build*.log |
| MFEM | CHIPCAE_ENABLE_MFEM=ON；MFEM 4.10.0；MFEM_USE_MPI/PETSC=ON | MFEMConfig.cmake；logs/cache-final.log |
| PETSc | 3.24.3；通过 MFEM 链接；CHIPCAE_ENABLE_PETSC=OFF 是独立发现开关，不能解读为实际无 PETSc | logs/dependencies.log；petscversion.h |
| hypre | 3.2.1；PETSC_HAVE_HYPRE=1；CHIPCAE_ENABLE_HYPRE=OFF，实际由 PETSc/MFEM 依赖带入 | MFEMTargets.cmake、petscvariables、HYPRE_config.h |
| MPI | CHIPCAE_ENABLE_MPI=ON；Open MPI 5.0.11；CHIPCAE_MPIEXEC=/workspace/tools/env/bin/mpiexec | logs/environment-initial.log；invocation.json |
| HDF5 | CHIPCAE_ENABLE_HDF5=ON；求解器链接 HDF5 1.14.6（serial）；h5py 3.16.0 链接 HDF5 2.0.0；NumPy 2.5.5 | logs/dependencies.log；logs/environment-initial.log |
| ECAD/OCCT | 均 ON；OCCT 7.6.3；CHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON；ODBPP_AVAILABLE=ON | logs/cache-final.log；build-release/import-assets/assembly-capabilities.json |
| 线程 / root | OMPI_ALLOW_RUN_AS_ROOT=1、OMPI_ALLOW_RUN_AS_ROOT_CONFIRM=1；OMP/OPENBLAS/MKL/BLIS/VECLIB/NUMEXPR 均设 1 | env.sh；每次 invocation.json |
| 运行库 | full-ctest-env.sh 后恢复 /workspace/tasks/shim 为 PATH 首项；OCCT lib 路径加入 LD_LIBRARY_PATH | env.sh；logs/dependencies.log（ldd） |

版本头文件及 MFEM 配置的实际摘录另存 `logs/dependency-versions.log`；表中依赖文件名指已安装依赖，完整位置由 cache-final.log 和 dependencies.log 确定。

资源门限在每次外层调用前读取 MemAvailable 和 1 分钟 load，要求 ≥4 GiB、≤6；等待与读数保存在 `logs/resource-gates.jsonl`，等待时间不计入 GNU time。运行中每 50 ms 检查子进程 RSS，超过 4096 MiB 则终止并记录。没有发生内存上限终止。np2 的 GNU time 最大 RSS 是被等待的子进程最大 footprint，**不是两个 rank 的内存之和**；这里仍包含 MPI 启动命令自身的开销。

环境准备的两次偏差均保留：首次配置因未提供既有 PieceUnion 测试所需参考参数失败（`logs/configure.log`），补入旧缓存的参考程序及其 SHA 后配置成功；本卡未运行该组测试。首次 assembly 基线因独立几何能力开关 OFF 而 SKIP（`baseline-initial-env/`，入口复测也返回 77，`entrypoints-initial-env/`）。开启真实编译开关并重新构建 importer 后才取得下表正式基线；早期 SKIP 没有算作通过。首次 CTest 的临时文件由共享 shim 放到任务临时目录并由既有测试清理；持久证据均在 S，此后 Python 运行设 TMPDIR=S/tmp。

### 未修改 main 的 CTest 基线（实测）

原始枚举输出（`baseline/listing/stdout.log`；脚本断言名称集合恰好为三项）：

```text
Test project /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/build-release
  Test #459: realcase_real_case_assembly
  Test #460: realcase_real_case_thermal
  Test #462: realcase_real_case_warpage

Total Tests: 3
```

| 测试 | 实际结果 | CTest 墙钟 | 证据 |
|---|---|---|---|
| realcase_real_case_thermal | Passed | 7.65 s | baseline/thermal-warpage/stdout.log |
| realcase_real_case_warpage | Passed | 15.17 s | baseline/thermal-warpage/stdout.log |
| realcase_real_case_assembly | Failed，重复材料 id，尚未进入求解 | 0.23 s | baseline/assembly/stdout.log |

thermal/warpage 组退出 0；assembly 组退出 8，`usage error: invalid or duplicate material id`。所有原始 stdout/stderr 与退出码都保留，未改变测试断言、TIMEOUT 或 SKIP 条件。三个 prescribed Python 入口随后在 scratch 补丁上执行：

| 入口 | 退出码 | 外层墙钟 | 证据 |
|---|---|---|---|
| test_real_case_thermal.py | 0 | 7.463 s | entrypoints/thermal/ |
| test_real_case_warpage.py | 0 | 88.699 s | entrypoints/warpage/ |
| test_real_case_assembly.py | 1 | 10.867 s | entrypoints/assembly/ |

assembly 入口退出 1 是 J 热场 500 步不收敛；按 brief 作为预期测量点保留，并非验收通过。thermal/warpage 入口退出 0。

### scratch 补丁、输入与比较口径

固定 main 中两处已知 assembly 阻塞仍在；只在 scratch 源码应用 `fcef228d8e06cd1b6341b7a77b93e7bf4dfb0b32`（已有材料 id 不重复追加）和 `2bf7c38d6aefecdc14c5d267a48f7590db10288e`（读取 region-only 层材料）。原补丁和实际差异保存在 `patches/fcef228d.patch`、`patches/2bf7c38d.patch`、`patches/applied.diff`；patch SHA-256 分别为 `82b47ac00385cb8aaea1a9df309b53909e767377a4f05a6131fe9d7d73d31c36`、`293626972fdcfe66ecc2c2965a259c986590919bc7627c56f731db82004c0c34`。两处均未入库，未修改 C++ 或数值逻辑。

用 thermal_params（warpage 共用）和 assembly_params 生成 params，再调用原驱动 `--out-root` 留存完整 inputs。每个夹具只冻结一份到 `frozen/<fixture>/`，包括所有引用文件及 profile_r1/r2；其 SHA-256、原 params/case 和生成 record 路径在 `input-inventory.json`。变体在 `variants/<fixture>/{J,D,G}/`。三者删掉 solver.linear 后的解析对象相同；所有非 case 文件 hash 相同；J/G 除 preconditioner 外完全相同，rtol 都精确为 1e-12；所有变体不写 max_iter。基准后再次核对 hash，没有输入被运行修改。

J=`{"preconditioner":"jacobi","rtol":1e-12}`；D=删除 solver.linear；G=`{"preconditioner":"gamg","rtol":1e-12}`。**读码结论**：D 使用产品默认 rtol=1e-8、max_iter=500、FVM gamg；J/G 使用 rtol=1e-12、max_iter=500。因此 D 与 J/G 的比较同时改变了预条件子选择和容差，无法把差异单独归因于 AMG。thermal 的 gamg 请求可实际映射到 hypre，实际 PC 只以 FVM_LINEAR 事件为据。

## 命令清单

左栏是 Linux box 的实际执行记录；右栏是已配置好构建/依赖后的平台中性模板。模板中的大写占位符由复现者替换。完整每次 argv、有效数值环境、cwd、退出码、stdout/stderr/time/events/manifest 路径保存在各 invocation.json；脚本仅在 S，不入库。

| box 实测命令 | 复现模板 |
|---|---|
| `git fetch origin`；`git rev-parse origin/main`；`git archive d74566d60b8184e2a3ec2de7277168ecd3cb2734 \| tar -x -C /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/source` | `ctest --test-dir BUILD -N -R "^(realcase_real_case_thermal\|realcase_real_case_warpage\|realcase_real_case_assembly)$"` |
| `free -g`；`cat /proc/loadavg`；`source /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/env.sh` | `ctest --test-dir BUILD -R "^(realcase_real_case_thermal\|realcase_real_case_warpage)$" --output-on-failure -j1` |
| `cmake -S "$BENCH_SOURCE" -B "$BENCH_BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release` 及下列配置参数 | `ctest --test-dir BUILD -R "^realcase_real_case_assembly$" --output-on-failure -j1` |
| `cmake --build "$BENCH_BUILD" --target chipcae-solve chipcae-import chipcae-preview sp4_step_fixtures -j2` | `python3 tests/integration/real_case_e2e/test_real_case_thermal.py SOURCE` |
| `python3 "$BENCH_ROOT/harness.py" baseline`；`python3 "$BENCH_ROOT/harness.py" entrypoints` | `python3 tests/integration/real_case_e2e/test_real_case_warpage.py SOURCE` |
| `python3 "$BENCH_ROOT/harness.py" generate` | `python3 tests/integration/real_case_e2e/test_real_case_assembly.py SOURCE` |
| `python3 "$BENCH_ROOT/benchmark.py" variants`；`python3 "$BENCH_ROOT/benchmark.py" matrix` | `python3 tools/vv/real_case_e2e.py FIXTURE --params PARAMS --source-root SOURCE --out-root OUTPUT --np 1 2 --repeat 2` |
| `/usr/bin/time -v -o /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/bench/thermal/J/np1_r1/time.log /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/build-release/apps/chipcae-solve/chipcae-solve --case /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/variants/thermal/J/case.json --profile /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/variants/thermal/J/profile_r1.json --out /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/bench/thermal/J/np1_r1/out` | `chipcae-solve --case CASE --profile PROFILE_R1 --out OUTPUT` |
| `/usr/bin/time -v -o /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/bench/thermal/J/np2_r1/time.log /workspace/tools/env/bin/mpiexec -n 2 /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/build-release/apps/chipcae-solve/chipcae-solve --case /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/variants/thermal/J/case.json --profile /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/variants/thermal/J/profile_r2.json --out /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/bench/thermal/J/np2_r1/out` | `mpiexec -n 2 chipcae-solve --case CASE --profile PROFILE_R2 --out OUTPUT` |
| `python3 "$BENCH_ROOT/benchmark.py" compare`；`python3 "$BENCH_ROOT/benchmark.py" diagnostics`；`python3 "$BENCH_ROOT/collect_dofs.py"` | `python3 COMPARISON_SCRIPT` |

以下是 box 实测 argv 的原样展开样例（没有省略参数）；27 次各自的完整命令仍以 invocation.json 为准：

```sh
ctest --test-dir /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/build-release -N -R '^(realcase_real_case_thermal|realcase_real_case_warpage|realcase_real_case_assembly)$'
ctest --test-dir /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/build-release -R '^(realcase_real_case_thermal|realcase_real_case_warpage)$' --output-on-failure -j1
ctest --test-dir /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/build-release -R '^realcase_real_case_assembly$' --output-on-failure -j1
python3 /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/source/tools/vv/real_case_e2e.py thermal --params /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/fixtures/thermal/params.json --source-root /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/source --out-root /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/generation/thermal --np 1 2 --repeat 2
/usr/bin/time -v -o /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/bench/thermal/J/np1_r1/time.log /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/build-release/apps/chipcae-solve/chipcae-solve --case /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/variants/thermal/J/case.json --profile /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/variants/thermal/J/profile_r1.json --out /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/bench/thermal/J/np1_r1/out
/usr/bin/time -v -o /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/bench/thermal/J/np2_r1/time.log /workspace/tools/env/bin/mpiexec -n 2 /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/build-release/apps/chipcae-solve/chipcae-solve --case /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/variants/thermal/J/case.json --profile /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/variants/thermal/J/profile_r2.json --out /workspace/vv-realcase-fvm-amg-convergence-bench-scratch/bench/thermal/J/np2_r1/out
```

实际配置依赖参数如下；PieceUnion 参数仅满足既有配置门，不是本基准测量对象。两次配置补参以及所有构建输出均保留在 logs。

```sh
-DCMAKE_PREFIX_PATH="/workspace/deps/jsoncons;/workspace/deps/istepcli-occt76/usr;/workspace/deps/ctecontract-hdf5;/workspace/tools/env"
-DMFEM_DIR=/workspace/deps-petsc-3.24.3/mfem/lib/cmake/mfem
-DCHIPCAE_BUILD_GUI=OFF -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_MPI=ON
-DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_OCCT=ON
-DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON
-DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE=/workspace/tasks/build-solve-ls-realcase-e2e-amg-default-tdd-release/apps/chipcae-solve/chipcae-solve
-DCHIPCAE_REGION_UNION_COMPARISON_BASE=520c9b5b23c6dd642634f0fde40a17d0d2b40831
```

## 三张夹具汇总表（实测）

共 27 次，键为 (fixture, setting, ranks, repeat)，覆盖断言通过；顺序为每个 fixture/setting 连续 np1 r1、np1 r2，再 np2 r1。基线、入口、输入保留和诊断均不计入 27 次。`rows.json` 为完整机器可读结果，`amg-failures.json` 保留所有 D/G reason<0 的原始行。

每个场的指标顺序是 **实际 PC / fallback；reason；迭代数（事件 / stderr）；事件 final_residual；stderr true_residual / norm_type；stderr physical residual；DoFs**。事件原字段为 residual，按驱动口径映射为 final_residual；不与 stderr 残差互相代替或换算。没有输出的指标逐项写“日志未提供”。成功事件不含数值 KSP reason；失败场通常没有 FVM_LINEAR，不能用输入请求冒充实际 PC。fallback=未见事件只表示未观察到回退日志。

DoFs 来自生成驱动记录，或完整成功的 J/G 输出经原 `_collect_primary` 收集（`dofs-sources.json`）。仅在去除 linear 后输入相同的夹具间复用；未在 D/失败输出上调用假定 linear 存在的 collector，未由 cut 导出多面体反推合并未知数。

### thermal

| 设置 / rank / 重复 | 退出 / 状态 | thermal 指标组 | elastic 指标组 | 墙钟 / 最大 RSS KiB | 原始证据目录（S 下） |
|---|---|---|---|---|---|
| J / np1 / r1 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=141/日志未提供<br>event=7.807843934330003e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=371/日志未提供<br>event=2.296276692955878e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.80 / 39704 | `bench/thermal/J/np1_r1/` |
| J / np1 / r2 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=141/日志未提供<br>event=7.807843934330003e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=371/日志未提供<br>event=2.296276692955878e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.75 / 39800 | `bench/thermal/J/np1_r2/` |
| J / np2 / r1 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=142/日志未提供<br>event=8.189633328084437e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=362/日志未提供<br>event=3.6196736520111794e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.74 / 40584 | `bench/thermal/J/np2_r1/` |
| D / np1 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6475492009078044e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23873e-06；DoFs=240 | 0:01.72 / 41136 | `bench/thermal/D/np1_r1/` |
| D / np1 / r2 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6475492009078044e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23873e-06；DoFs=240 | 0:01.72 / 41224 | `bench/thermal/D/np1_r2/` |
| D / np2 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6926757641858695e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | gamg / 未见事件<br>reason=日志未提供；its=490/日志未提供<br>event=3.89196949359716e-06<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.81 / 45596 | `bench/thermal/D/np2_r1/` |
| G / np1 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=6.180740068644167e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23853e-06；DoFs=240 | 0:01.75 / 41040 | `bench/thermal/G/np1_r1/` |
| G / np1 / r2 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=6.180740068644167e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23853e-06；DoFs=240 | 0:01.74 / 41504 | `bench/thermal/G/np1_r2/` |
| G / np2 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=5.006902791541211e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=2.85596e-06；DoFs=240 | 0:02.04 / 42136 | `bench/thermal/G/np2_r1/` |

### warpage

| 设置 / rank / 重复 | 退出 / 状态 | thermal 指标组 | elastic 指标组 | 墙钟 / 最大 RSS KiB | 原始证据目录（S 下） |
|---|---|---|---|---|---|
| J / np1 / r1 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=141/日志未提供<br>event=7.807843934330003e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=371/日志未提供<br>event=2.296276692955878e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.72 / 39824 | `bench/warpage/J/np1_r1/` |
| J / np1 / r2 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=141/日志未提供<br>event=7.807843934330003e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=371/日志未提供<br>event=2.296276692955878e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.71 / 39620 | `bench/warpage/J/np1_r2/` |
| J / np2 / r1 | 0 / 完成 | jacobi / 未见事件<br>reason=日志未提供；its=142/日志未提供<br>event=8.189633328084437e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | jacobi / 未见事件<br>reason=日志未提供；its=362/日志未提供<br>event=3.6196736520111794e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.75 / 41096 | `bench/warpage/J/np2_r1/` |
| D / np1 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6475492009078044e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23873e-06；DoFs=240 | 0:01.73 / 41556 | `bench/warpage/D/np1_r1/` |
| D / np1 / r2 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6475492009078044e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23873e-06；DoFs=240 | 0:01.71 / 41196 | `bench/warpage/D/np1_r2/` |
| D / np2 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=7/日志未提供<br>event=3.6926757641858695e-10<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | gamg / 未见事件<br>reason=日志未提供；its=490/日志未提供<br>event=3.89196949359716e-06<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=240 | 0:01.78 / 45608 | `bench/warpage/D/np2_r1/` |
| G / np1 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=6.180740068644167e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23853e-06；DoFs=240 | 0:01.73 / 41464 | `bench/warpage/G/np1_r1/` |
| G / np1 / r2 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=6.180740068644167e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=5.23853e-06；DoFs=240 | 0:01.75 / 41192 | `bench/warpage/G/np1_r2/` |
| G / np2 / r1 | 1 / 不收敛 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=5.006902791541211e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=80 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=2.85596e-06；DoFs=240 | 0:01.83 / 42296 | `bench/warpage/G/np2_r1/` |

### assembly

| 设置 / rank / 重复 | 退出 / 状态 | thermal 指标组 | elastic 指标组 | 墙钟 / 最大 RSS KiB | 原始证据目录（S 下） |
|---|---|---|---|---|---|
| J / np1 / r1 | 1 / 不收敛 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=3.4215820264494812e-06 / norm=unpreconditioned<br>physical=日志未提供；DoFs=10432 | 日志未提供 / 未见事件<br>reason=日志未提供；its=日志未提供/日志未提供<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:01.75 / 91092 | `bench/assembly/J/np1_r1/` |
| J / np1 / r2 | 1 / 不收敛 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=3.4215820264494812e-06 / norm=unpreconditioned<br>physical=日志未提供；DoFs=10432 | 日志未提供 / 未见事件<br>reason=日志未提供；its=日志未提供/日志未提供<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:01.74 / 91040 | `bench/assembly/J/np1_r2/` |
| J / np2 / r1 | 1 / 不收敛 | 日志未提供 / 未见事件<br>reason=-3；its=日志未提供/500<br>event=日志未提供<br>true=3.4215869741224492e-06 / norm=unpreconditioned<br>physical=日志未提供；DoFs=10432 | 日志未提供 / 未见事件<br>reason=日志未提供；its=日志未提供/日志未提供<br>event=日志未提供<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:01.72 / 80584 | `bench/assembly/J/np2_r1/` |
| D / np1 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=9.757858958729046e-09<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=54/日志未提供<br>event=5.915405040522953e-08<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:03.65 / 234104 | `bench/assembly/D/np1_r1/` |
| D / np1 / r2 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=10/日志未提供<br>event=9.757858958729046e-09<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=54/日志未提供<br>event=5.915405040522953e-08<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:03.71 / 234164 | `bench/assembly/D/np1_r2/` |
| D / np2 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=11/日志未提供<br>event=2.455745380853402e-09<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=55/日志未提供<br>event=6.381404182011774e-08<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:03.25 / 195728 | `bench/assembly/D/np2_r1/` |
| G / np1 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=15/日志未提供<br>event=7.177361605745808e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=89/日志未提供<br>event=6.151935073135305e-12<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:04.05 / 233900 | `bench/assembly/G/np1_r1/` |
| G / np1 / r2 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=15/日志未提供<br>event=7.177361605745808e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=89/日志未提供<br>event=6.151935073135305e-12<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:04.10 / 234052 | `bench/assembly/G/np1_r2/` |
| G / np2 / r1 | 0 / 完成 | hypre / 未见事件<br>reason=日志未提供；its=16/日志未提供<br>event=4.0844024414772485e-13<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=10432 | gamg / 未见事件<br>reason=日志未提供；its=90/日志未提供<br>event=6.412820922089788e-12<br>true=日志未提供 / norm=日志未提供<br>physical=日志未提供；DoFs=31296 | 0:03.50 / 196028 | `bench/assembly/G/np2_r1/` |

每个证据目录含 invocation.json、stdout.log、stderr.log、time.log、events.json；输出为 out/events.bin 和（若完成）out/manifest.json 及其 steps[0].file。缺失 manifest 是不可用，不代表相同或通过。

非收敛之外的非零退出：未观察到。

## AMG 失败格清单（实测）

以下逐条来自 D/G stderr；np2 若输出多个 rank 的失败行，全部保留，未有 rank 标识时不猜测归属。脚本独立扫描全部 D/G 的 reason<0 行并与清单逐条比较（含重复次数），没有遗漏。

- `thermal/D/np1_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23873e-06 KSP failure reason=-3 iterations=500 physical residual=5.23873e-06
  ```

- `thermal/D/np1_r2`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23873e-06 KSP failure reason=-3 iterations=500 physical residual=5.23873e-06
  ```

- `thermal/G/np1_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23853e-06 KSP failure reason=-3 iterations=500 physical residual=5.23853e-06
  ```

- `thermal/G/np1_r2`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23853e-06 KSP failure reason=-3 iterations=500 physical residual=5.23853e-06
  ```

- `thermal/G/np2_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=2.85596e-06 KSP failure reason=-3 iterations=500 physical residual=2.85596e-06
  ```

- `warpage/D/np1_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23873e-06 KSP failure reason=-3 iterations=500 physical residual=5.23873e-06
  ```

- `warpage/D/np1_r2`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23873e-06 KSP failure reason=-3 iterations=500 physical residual=5.23873e-06
  ```

- `warpage/G/np1_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23853e-06 KSP failure reason=-3 iterations=500 physical residual=5.23853e-06
  ```

- `warpage/G/np1_r2`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=5.23853e-06 KSP failure reason=-3 iterations=500 physical residual=5.23853e-06
  ```

- `warpage/G/np2_r1`，elastic，原始行：

  ```text
  chipcae-solve: fvm.elastic: Krylov residual=2.85596e-06 KSP failure reason=-3 iterations=500 physical residual=2.85596e-06
  ```

## 逐位一致结果（实测）

直接用 h5py/NumPy 比较 np1 r1/r2；先比 manifest 的 steps[0]["file"]，再比全部 dataset 路径、shape、dtype，最后逐个 numpy.array_equal 比 VTKHDF/*/PointData/{T,U}。这是直接比较，**不是 C7 判定**。原始比较在 repeat-comparison.json；复核结果在 evidence-audit.json。空数组不提供有效的一致性证据，逐项标为“不可用（空数组）”；四组“一致”仅由非空 hex T/U 支撑，thermal/warpage 的 shape 分别为 [150] / [150, 3]，assembly 为 [14309] / [14309, 3]，dtype 均为 float64。max|Δ| 仅是非空数组的最大绝对差，未更换容差。

| 夹具 / 设置 | manifest 文件名 / datasets 元数据 | T、U 直接比较 |
|---|---|---|
| thermal / J | ['out/step-0.vtkhdf', 'out/step-0.vtkhdf']；路径=True；shape/dtype=True | 一致<br>VTKHDF/cut/PointData/T: 不可用（空数组）<br>VTKHDF/cut/PointData/U: 不可用（空数组）<br>VTKHDF/eb_surface/PointData/T: 不可用（空数组）<br>VTKHDF/eb_surface/PointData/U: 不可用（空数组）<br>VTKHDF/hex/PointData/T: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/hex/PointData/U: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/particles/PointData/T: 不可用（空数组）<br>VTKHDF/particles/PointData/U: 不可用（空数组） |
| thermal / D | 不可用：缺少输出 | 不可用<br>不可用 |
| thermal / G | 不可用：缺少输出 | 不可用<br>不可用 |
| warpage / J | ['out/step-0.vtkhdf', 'out/step-0.vtkhdf']；路径=True；shape/dtype=True | 一致<br>VTKHDF/cut/PointData/T: 不可用（空数组）<br>VTKHDF/cut/PointData/U: 不可用（空数组）<br>VTKHDF/eb_surface/PointData/T: 不可用（空数组）<br>VTKHDF/eb_surface/PointData/U: 不可用（空数组）<br>VTKHDF/hex/PointData/T: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/hex/PointData/U: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/particles/PointData/T: 不可用（空数组）<br>VTKHDF/particles/PointData/U: 不可用（空数组） |
| warpage / D | 不可用：缺少输出 | 不可用<br>不可用 |
| warpage / G | 不可用：缺少输出 | 不可用<br>不可用 |
| assembly / J | 不可用：缺少输出 | 不可用<br>不可用 |
| assembly / D | ['out/step-0.vtkhdf', 'out/step-0.vtkhdf']；路径=True；shape/dtype=True | 一致<br>VTKHDF/cut/PointData/T: 不可用（空数组）<br>VTKHDF/cut/PointData/U: 不可用（空数组）<br>VTKHDF/eb_surface/PointData/T: 不可用（空数组）<br>VTKHDF/eb_surface/PointData/U: 不可用（空数组）<br>VTKHDF/hex/PointData/T: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/hex/PointData/U: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/particles/PointData/T: 不可用（空数组）<br>VTKHDF/particles/PointData/U: 不可用（空数组） |
| assembly / G | ['out/step-0.vtkhdf', 'out/step-0.vtkhdf']；路径=True；shape/dtype=True | 一致<br>VTKHDF/cut/PointData/T: 不可用（空数组）<br>VTKHDF/cut/PointData/U: 不可用（空数组）<br>VTKHDF/eb_surface/PointData/T: 不可用（空数组）<br>VTKHDF/eb_surface/PointData/U: 不可用（空数组）<br>VTKHDF/hex/PointData/T: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/hex/PointData/U: 一致，max&#124;Δ&#124;=0.0<br>VTKHDF/particles/PointData/T: 不可用（空数组）<br>VTKHDF/particles/PointData/U: 不可用（空数组） |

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

**实测**：两夹具的 elastic monitor 均输出 0–500 步及 DIVERGED_ITS；以 thermal 夹具为例，monitor true resid norm 从 4.142849964758e+01 到 5.238731855293e-06，最后 ||r(i)||/||b|| 为 1.322094386110e-08。这里的 monitor 名称和精度原样保留，不与基准 stderr 的 physical residual 或 solver 事件互换。预算实验仍是 500 步、reason=-3、physical residual=5.23873e-06，未观察到 5000 生效；view 显示 maximum iterations=500、relative=1e-08、right preconditioning、UNPRECONDITIONED norm、240×240 矩阵。

**读码结论**：elastic 的选项白名单允许以上诊断名；虽然先 KSPSetFromOptions，refinement 循环又按 p.max_iter - its 重设预算，符合本次预算实验仍为 500 的观察。thermal 则从 KSPGetTolerances 读取配置预算。基准中没有 D thermal 失败，故本次没有对 thermal 做这三项实验，其选项效果未观察到，不能据 elastic 的结果推断 thermal 选项无效。elastic 外层 PC 是 shell（Ritz + GAMG）；view 确认外层矩阵挂有 null space 和 near null space，内部 GAMG 层数、平滑器和近零空间配置详情仍是“日志未提供”。出处：source/solvers/fvm/elastic/src/elastic.cpp（validate_elastic_options、KSPSetFromOptions、refinement 循环），source/solvers/fvm/src/thermal.cpp（配置 tolerances）。

## 与引用数字的并排对比

| 来源 / 性质 | 夹具、设置、rank | 数字与口径 |
|---|---|---|
| 12-05 M3，引用，未复测 | assembly；Jacobi 对 hypre/gamg | 热 Jacobi 781–783 步、hypre 15 步；力 Jacobi 1044 步、gamg 约 102 步。出处：handoff/rulings/solve-realcase-fvm-thermal-converge.md；同文件还记载诊断预算 5000，不能与本卡 500 步预算当作等价实验。 |
| amg-default 实施日志，引用，未复测 | thermal/warpage 默认 AMG；np1/np2；基线 520c9b5b | 力场 reason=-3、500 步，physical residual np1=5.23853e-06、np2=2.85596e-06。出处：/workspace/tasks/logs/solve-ls-realcase-e2e-amg-default-last.md。 |
| vv 12-12 探针，引用，未复测 | assembly J / G | J 热 500 步 reason=-3，true_residual=2.2658280299781706e-05；G 端到端 exit=0。出处：brief 引用 /workspace/vv-card-1212/probe-assembly*.log。 |
| 本卡，实测 | thermal / J | np1 exit=0，thermal: its=141, event=7.807843934330003e-13, true=日志未提供, physical=日志未提供；elastic: its=371, event=2.296276692955878e-10, true=日志未提供, physical=日志未提供<br>np2 exit=0，thermal: its=142, event=8.189633328084437e-13, true=日志未提供, physical=日志未提供；elastic: its=362, event=3.6196736520111794e-10, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | thermal / D | np1 exit=1，thermal: its=7, event=3.6475492009078044e-10, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=5.23873e-06<br>np2 exit=0，thermal: its=7, event=3.6926757641858695e-10, true=日志未提供, physical=日志未提供；elastic: its=490, event=3.89196949359716e-06, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | thermal / G | np1 exit=1，thermal: its=10, event=6.180740068644167e-13, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=5.23853e-06<br>np2 exit=1，thermal: its=10, event=5.006902791541211e-13, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=2.85596e-06 |
| 本卡，实测 | warpage / J | np1 exit=0，thermal: its=141, event=7.807843934330003e-13, true=日志未提供, physical=日志未提供；elastic: its=371, event=2.296276692955878e-10, true=日志未提供, physical=日志未提供<br>np2 exit=0，thermal: its=142, event=8.189633328084437e-13, true=日志未提供, physical=日志未提供；elastic: its=362, event=3.6196736520111794e-10, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | warpage / D | np1 exit=1，thermal: its=7, event=3.6475492009078044e-10, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=5.23873e-06<br>np2 exit=0，thermal: its=7, event=3.6926757641858695e-10, true=日志未提供, physical=日志未提供；elastic: its=490, event=3.89196949359716e-06, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | warpage / G | np1 exit=1，thermal: its=10, event=6.180740068644167e-13, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=5.23853e-06<br>np2 exit=1，thermal: its=10, event=5.006902791541211e-13, true=日志未提供, physical=日志未提供；elastic: its=500, event=日志未提供, true=日志未提供, physical=2.85596e-06 |
| 本卡，实测 | assembly / J | np1 exit=1，thermal: its=500, event=日志未提供, true=3.4215820264494812e-06, physical=日志未提供；elastic: its=日志未提供, event=日志未提供, true=日志未提供, physical=日志未提供<br>np2 exit=1，thermal: its=500, event=日志未提供, true=3.4215869741224492e-06, physical=日志未提供；elastic: its=日志未提供, event=日志未提供, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | assembly / D | np1 exit=0，thermal: its=10, event=9.757858958729046e-09, true=日志未提供, physical=日志未提供；elastic: its=54, event=5.915405040522953e-08, true=日志未提供, physical=日志未提供<br>np2 exit=0，thermal: its=11, event=2.455745380853402e-09, true=日志未提供, physical=日志未提供；elastic: its=55, event=6.381404182011774e-08, true=日志未提供, physical=日志未提供 |
| 本卡，实测 | assembly / G | np1 exit=0，thermal: its=15, event=7.177361605745808e-13, true=日志未提供, physical=日志未提供；elastic: its=89, event=6.151935073135305e-12, true=日志未提供, physical=日志未提供<br>np2 exit=0，thermal: its=16, event=4.0844024414772485e-13, true=日志未提供, physical=日志未提供；elastic: its=90, event=6.412820922089788e-12, true=日志未提供, physical=日志未提供 |

历史数字与本卡残差定义、容差、预算、依赖和固定源码版本未全部一致；只并列事实，不宣称 residual/event residual/true_residual/physical residual 等价，不把绝对残差换算为相对残差，也不据此证明前向误差或既有 C7/C8。

实测与引用的共同点或不同点：12-05 的 Jacobi 781–783 / 1044 步超过本卡未改变的 500 步预算，本卡不能复现这些完整收敛步数；本次 assembly G 热场 np1=15 步与历史 15 一致，np2=16 步，力场 89/90 步与历史约 102 不同。本次 assembly J 的 true_residual≈3.42e-06 与 vv 探针 2.2658280299781706e-05 不同，G exit=0 的结局相同。thermal/warpage G 的 500 步及 physical residual 5.23853e-06 / 2.85596e-06 与 amg-default 引用数字相同；D 则 np1=5.23873e-06、np2 在 490 步 exit=0，与该引用不完全一致。D/G 有效 rtol 不同，不能将这一差异单独归因于进程数或 AMG。即使数字相同，也不宣称历史与本次实验等价。

### 夹具实际输出与材料对照（实测）

下表从完成的输出 manifest 和 CellData/material_id、FieldData/material_names 读取，材料性质仅引用对应冻结的示意材料输入；不是对真实物性的认证。证据：fixture-characterization.json。

| 夹具 | 实际 manifest 网格 | 实际落入输出的材料 / 输入参数 |
|---|---|---|
| thermal | {'nx0': 4, 'ny0': 4, 'L': 0, 'padded_cells': 0, 'void_cells': 0, 'nz': 5, 'mesh_sha256': '7672298e3c5b75c6557d348d4ff2724efda6b97aed8fd30b5acbc3d143c5ae6f'} | fr4_eq: conductivity=0.3 W/(m·K), E=[25000000000.0] Pa |
| warpage | {'nx0': 4, 'ny0': 4, 'L': 0, 'padded_cells': 0, 'void_cells': 0, 'nz': 5, 'mesh_sha256': '7672298e3c5b75c6557d348d4ff2724efda6b97aed8fd30b5acbc3d143c5ae6f'} | fr4_eq: conductivity=0.3 W/(m·K), E=[25000000000.0] Pa |
| assembly | {'nx0': 20, 'ny0': 10, 'L': 2, 'padded_cells': 0, 'void_cells': 5568, 'nz': 5, 'mesh_sha256': 'bbb394ee58b82e93fbb1307e2cc370f21f9ef4f2407a1280a06bac59f0f453f2'} | copper: conductivity=394 W/(m·K), E=[127000000000] Pa<br>fr4_eq: conductivity=3.1 W/(m·K), E=[25000000000.0] Pa |

thermal/warpage 的当前 4×4 粗网格输出只有 fr4_eq，虽然库中存在 cu，不能据库参数声称矩阵具有铜/FR4 的导热对比。assembly 在实际输出含 copper 与 fr4_eq 时，冻结参数的导热系数比为 394/3.1≈127.10，E 比为 127/25=5.08；两者材料分布与结构均不同。相同夹具内 J/D/G 的材料与约束完全相同；夹具之间的差异不能单独确立 AMG 失败根因。

## 未决问题与建议归属

以下为事实与归属，不提出放宽门、容差或提高预算的修法。

| 事实 | 归属 |
|---|---|
| 不收敛的 fixture/setting/rank/repeat 和场以 AMG 清单及三张表为准；J 的 assembly 热失败也保留。下游 elastic 未运行则不可判定。 | M3-LS |
| 同一夹具变体的网格、材料、载荷、3-2-1 约束及其余 case 字段相同，唯一可写位置是 linear；D 的有效 rtol 与 J/G 不同。 | M3-LS / vv |
| thermal：请求 mesh={'type': 'aligned_cartesian_cut', 'nx': 4, 'ny': 4, 'levels': 0, 'max_ratio': 100, 'min_elems_per_layer': 1}；DoFs thermal=80、elastic=240（generation/thermal/20261212_d74566d/thermal/run_record.json）；约束={'rigid': '3-2-1'}。输入 hash 在 input-inventory.json。 | vv / M3-LS |
| warpage：请求 mesh={'type': 'aligned_cartesian_cut', 'nx': 4, 'ny': 4, 'levels': 0, 'max_ratio': 100, 'min_elems_per_layer': 1}；DoFs thermal=80、elastic=240（generation/warpage/20261212_d74566d/warpage/run_record.json）；约束={'rigid': '3-2-1'}。输入 hash 在 input-inventory.json。 | vv / M3-LS |
| assembly：请求 mesh={'type': 'aligned_cartesian_cut', 'nx': 4, 'ny': 4, 'levels': 0, 'max_ratio': 100, 'min_elems_per_layer': 1}；DoFs thermal=10432、elastic=31296（bench/assembly/G/np1_r1/driver-primary.json）；约束={'rigid': '3-2-1'}。输入 hash 在 input-inventory.json。 | vv / M3-LS |
| thermal 与 warpage 使用相同 board_4layer.xml/map fixture；assembly 使用 board_2layer.xml 并加铜 lid/stiffener、fr4_eq/copper 材料库。示意材料只证明链路；不同夹具的材料空间分布不能视为相同矩阵。 | vv / M3-LS |
| 成功事件无正 KSP reason；失败场常无实际 PC 事件；cut 控制体未知数缺导出契约时 DoFs 不可获得。报告保持缺项，未添加接口补日志。 | M3-LS / IO |
| 两处 assembly 测试侧补丁只在 scratch；本卡没有修复或修改现有测试。 | vv / INT |

执行偏差：没有可继承的新增 RED 测试，按报告卡范围仅复用既有测试；首次环境准备出现配置缺参和 assembly SKIP，均保留，环境补齐后取得正式基线。直接比较脚本初次遇到失败 manifest 的空 steps 列表报错，随后按缺输出修正为“不可用”并重新比较，没有重跑任何基准求解；未新增入库脚本。没有修改任何入库产品、接口、schema、CMake、原测试或 clang-format 适用的 C/C++ 文件；未运行完整 CTest。

最终静态核对：分支相对 origin/main 的三点 diff 仅本 README；所有 scratch 文件在仓库之外。git diff --check 通过；27 唯一键、输入不变、AMG 失败行完整性、np1 文件/数组比较均由 scratch 脚本复核。构建与测试只用 shim PATH 上的普通 cmake/ctest 名称，构建 -j2；没有 push。

### 本轮证据复核（2026-12-12，Asia/Shanghai）

本轮从 bf7cc6ef7024b565c3c6d05940f3479c56a679af 接续，只修订和核验报告。该提交只新增本报告，没有新增失败验收测试；没有可继承的 RED 测试。本轮未 fetch、未重新构建、未重跑求解或诊断，继续使用上述已固定的 d74566d60b8184e2a3ec2de7277168ecd3cb2734 实测证据，没有拼接其他基线。复核时本地 origin/main 为 d35818f3bebf480c7f1ead935efdd7b24927df49，不代表本轮重新取得的远端状态。开工 free -g 的 available 为 6 GiB，load=31.39，超过 brief 的运行上限 6，因此本轮只做静态枚举和证据读取；本节不声称取得新的构建或测试执行结果。

| 本轮复核项 | 结果 / 原始证据 |
|---|---|
| CTest 静态枚举 | 同上三个名称，Total Tests: 3，exit=0；logs/recheck-listing.log。仅枚举，不算测试通过。 |
| 原验证脚本 | verify.py 原样运行通过；27 唯一调用，14 次 exit=0、13 次不收敛、0 次其他失败；6 次独立诊断；logs/recheck-verify.log。 |
| 独立原始证据核验 | evidence_audit.py 重新 decode_events 读取全部 27 个 events.bin，与保存的事件和表格指标核对；调用 argv、profile、退出码、GNU time 字段、实际 pc、fallback 及 10 条 D/G 负 reason 原文完整；logs/evidence-audit-after.log。 |
| 冻结与源码 | 39 个冻结文件的当前 SHA-256 全部等于测量前 input-inventory.json；原验证脚本另核对 J/D/G 的规定 linear 及其余文件不变。scratch 源码 HEAD 与固定 SHA 相同，当前 git diff 逐字等于 patches/applied.diff。 |
| 非空直接比较 | 4 组一致、5 组不可用；8 个非空 T/U 数据集 array_equal=True，max&#124;Δ&#124;=0；24 个空数据集均不作为有效一致证据。逐项 shape/dtype/状态在 evidence-audit.json。 |
| 证据定位 | 本轮读取的原始日志、事件、调用记录及冻结输入的 SHA-256 清单为 evidence-audit-files.sha256；它是本轮保存的快照，不冒充测量当时的完整性签名。 |

本轮偏差：复用已有完整测量，未建立新基线；将原表空数组的“一致”改为“不可用（空数组）”，保留四组非空 T/U 的一致结果和五组缺输出的不可用结果。scratch 新增的报告断言先因 VTKHDF/cut/PointData/T 被标“一致”而失败（logs/evidence-audit-before.log），修订后通过；它不是入库新增验收测试，也不是求解器修复。既有 assembly 基线重复 id 失败及 J 热场不收敛是 brief 要求记录的数据点，保持 Failed，未改任何断言。格式化不适用：本轮只改 Markdown，没有 C/C++ 文件。

① 没有修改任何入库门值、期望、rtol 数值或 max_iter。27 次基准严格保留规定的 J/G rtol=1e-12、D 产品默认 rtol=1e-8、预算 500；只有标明“对照实验，非修复”的 PETSC_OPTIONS 单独尝试预算 5000，未改变基准设置，也未作为修复。

② 没有把任何 SKIP 或失败格写成通过；缺失日志和下游结果写“日志未提供”，缺失输出的重复比较写“不可用”。
