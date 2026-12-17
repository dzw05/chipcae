# #483 P1 隔离取证与独立主线装配回归

取证日期：2026-12-17（box / CPU）。原始证据根目录：`/workspace/tasks/vv-int-hrv-p1-isolation-evidence`（以下索引均相对此目录）。仓库中仅保留本脱敏说明。

前次实测状态（未重跑）：**BLOCKED-OUT-OF-SCOPE，HOLD 保持**。A 标签轮 32 Passed / 4 Failed / 2 Skipped；unit 专跑 Passed；M3 四项 Passed；assembly 三次 Failed。范围外事件断言触发用户停止规则，P1/M 数值验收未运行，不能声明 HRV 通过或 P1 因果。三端 Release 构建成功仅是构建证据。

## 2026-12-17 续做复核（实测身份与存量证据；未重跑验收）

本次在既有实现与主线合并之上续做，起始 HEAD 为 `97799996c30bd9d99cc24b4ce8cb0b8a5165f045`；保留空 TDD 检查点 `eb3ae747cc2cad38bbeafccd100e2fe30562d5fc` 和前次报告提交 `583b3638351dfcd8d99fa0d435ab944557d545e1`，不重写历史、不新增 failing-acceptance 提交。brief 当前没有修订章节；唯一可改文件仍为本 README。文档卡不新增或修改测试断言。

本次开工实际刷新 origin/main，固定 **M_resume=`22bd8afb6e3223843cd97c01ad7ed1544dc3781f`**。下文原轮次的所有 M（包括路径 `M/`、配置、构建、注册及表格）均特指 **M_prior=`08d5f80525ba4a7169e9c56f2fa49721de869498`**，不能当作 M_resume 的证据。没有复用旧 M 构建来验证新 M。

| 本次对象/检查 | 结果 | 证据定位 |
|---|---|---|
| P1 唯一父提交=A，P2→A、A→P1、P1→H、H→M_resume、P1→M_resume | 全部 exit=0，身份符合 | `P1-parents/`、`P2-A/`、`A-P1/`、`P1-H/`、`H-M/`、`P1-M/` |
| H 完整对象；A..H / P1..H | H 符合 brief，11 / 10 | `H-object/`、`A-H-count/`、`P1-H-count/` |
| A..P1 完整 log/stat/diff | 仅 #483，3 文件 +144/−1 | `A-P1-{log,stat,diff}/` |
| 既有 A/P1/M_prior 取证工作树 | SHA 各符合原固定值，porcelain 均空 | `{A,P1,M}-evidence-{head,status}/` |
| 既有总索引复核 | 1239 文件全部存在且 SHA256 匹配；缺失/不匹配=0 | `prior-index-validation.json` |
| 标签轮和三次专跑 assembly 归档 | 4 份各 17 文件；SHA256 全匹配，原临时目录已清理 | `archives-validation.json` |
| 阻塞所涉夹具与事件源码 A→HEAD、A→M_resume | 两文件四次 diff 均空，exit=0 | `{fixture,events}-A-{HEAD,M}/` |
| M_resume 独立空目录 Release 构建、注册检查、assembly 三次 | NotRun；未建立新取证树，未产生 CTest 退出码 | 既有范围外阻塞触发停止规则；INFRA 执行缺口，非 M3 数值失败 |

本节索引根目录为 `/workspace/tasks/vv-int-hrv-p1-isolation-resume-20261217`；正文原索引继续相对前次证据根目录。前次日志未覆盖；本次审计命令及独立哈希索引留在仓库外。存量日志复核不算本次 CTest 实跑或 Release 构建。

停止依据仍为 `A/vv/stdout.log:52–63` 的 `field_compare_fem_fvm` 失败：`tests/integration/field_compare/fixtures.py:244` 要求事件含 `3-2-1 constrained_dofs=6 (3+2+1)`，实际 FVM 事件缺该行。该断言与 `apps/chipcae-solve/src/pipeline.cpp` 自 A 至 HEAD、M_resume 均未改动。本次仅核对日志和源码，不由事件缺失推断物理约束或数值错误。归属 INT 夹具 / M3 事件边界；修复需改本 README 以外文件。按用户“stop iterating…Do not keep retrying”规则，不启动新的构建、CTest、辅助求解或环境重试，也不把旧构建/注册视为新 M 的通过证据。其余已知红项、跳过及全部未运行项保留原表。

本次相对原计划的偏离：保留前次三个隔离环境与全部失败现场，仅更新身份与存量证据审计；未重建 A/P1/M_resume，未继续 P1 或 M_resume 验收。原计划执行不完整，HRV 未通过；此处没有新增红或新增跳过的实跑结果，新 M 全部未运行，不能作 P1 因果或当前主线回归判断。范围外阻塞交模块架构师；旧简报第 10 条及 HOLD 仍待首席与 vv 书面裁定。真实板、Mac 未验证。

本次完整只读 Git 命令（每条 exit=0；`cwd` 与原始 stdout/stderr 见各目录 `result.json`）：

```bash
git rev-parse HEAD
git status --porcelain=v1
git fetch origin main
git rev-parse origin/main
git rev-list --parents -1 4e048294db17e0de48293ada7cc6fb550c805ff6
git rev-parse '0b975188babe4a21d5004570358cca0da7b7f010^{commit}'
git merge-base --is-ancestor 4c9b1aa3bed903e05b5f654538fa32188033c2b5 3785413d42c53e312fdd984d6f38952a2bf049f2
git merge-base --is-ancestor 3785413d42c53e312fdd984d6f38952a2bf049f2 4e048294db17e0de48293ada7cc6fb550c805ff6
git merge-base --is-ancestor 4e048294db17e0de48293ada7cc6fb550c805ff6 0b975188babe4a21d5004570358cca0da7b7f010
git merge-base --is-ancestor 0b975188babe4a21d5004570358cca0da7b7f010 22bd8afb6e3223843cd97c01ad7ed1544dc3781f
git merge-base --is-ancestor 4e048294db17e0de48293ada7cc6fb550c805ff6 22bd8afb6e3223843cd97c01ad7ed1544dc3781f
git log '--format=%H %P %s' 3785413d42c53e312fdd984d6f38952a2bf049f2..4e048294db17e0de48293ada7cc6fb550c805ff6
git diff --stat 3785413d42c53e312fdd984d6f38952a2bf049f2 4e048294db17e0de48293ada7cc6fb550c805ff6
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2 4e048294db17e0de48293ada7cc6fb550c805ff6
git rev-list --count 3785413d42c53e312fdd984d6f38952a2bf049f2..0b975188babe4a21d5004570358cca0da7b7f010
git rev-list --count 4e048294db17e0de48293ada7cc6fb550c805ff6..0b975188babe4a21d5004570358cca0da7b7f010
git rev-parse HEAD
git status --porcelain=v1
git rev-parse HEAD
git status --porcelain=v1
git rev-parse HEAD
git status --porcelain=v1
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2 97799996c30bd9d99cc24b4ce8cb0b8a5165f045 -- tests/integration/field_compare/fixtures.py
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2 22bd8afb6e3223843cd97c01ad7ed1544dc3781f -- tests/integration/field_compare/fixtures.py
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2 97799996c30bd9d99cc24b4ce8cb0b8a5165f045 -- apps/chipcae-solve/src/pipeline.cpp
git diff 3785413d42c53e312fdd984d6f38952a2bf049f2 22bd8afb6e3223843cd97c01ad7ed1544dc3781f -- apps/chipcae-solve/src/pipeline.cpp
```

## 范围与证据口径

本卡仅新增本 README；未改源码、测试、CMake、接口、schema、参数、门值或冻结夹具。所有工作树、构建、采集脚本、原始日志及合成输入输出在仓库外。实测、读码、引用与未验证分别标注；注册与采集器自检不计为数值验收通过。

真实板、Mac 未验证。`realcase_real_case_thermal`、`realcase_real_case_warpage` 各为「真实板 kind，本卡不运行，未验证，不算通过」。既有合成 assembly 入口保留热/力子求解与 W4 检查，本次 A 在材料校验中止，均未执行；没有调用两个独立真实板 kind。

HOLD 保持；本卡不写回 #497、不判解除、不触发 N3/RB-1、不恢复下游，不重启已关闭的 FVM 力学交叉验证。旧简报第 10 条关于“只差 P1”与“开工主线”的冲突，仍待首席与 vv 书面裁定。独立 M 结果不并入 A/P1，也不补齐任一侧缺证。

## 静态核查（读码）

- `test_real_case_assembly.py::assembly_params(root, source)` 先沿既有规则把每种材料的 elastic/thermal_expansion 温度表及各列截取首项，设 constant/clamp；其它内容及材料顺序保留。P1 只在追加 fr4_eq/copper 前按大小写敏感 ID 查找；已有 ID 跳过，缺失项才从首材料深拷贝追加。`Copper` 与 `copper` 不合并。
- A 未显式提供 linear，驱动因此请求 jacobi/1e-12；P1 显式请求 `{"preconditioner":"gamg","rtol":1e-12}`，仍不写 max_iter。这是 #483 的既有变更，不是本卡调参。请求值须与事件实际 PC 区分；本卡没有另做 jacobi、direct 或其它参数实验。
- `tools/vv/real_case_e2e.py::_expected_materials(stack, parts)` 原来直接读 board 层 `material`；P1 在该键存在时继续优先读它，否则读取 `regions[*].material`，默认 body=board；非 board 层排除，请求的 parts 材料始终纳入，集合去重。没有改 A2 的包含关系。
- `test_real_case_unit.py` 新增 137 行：6 个夹具用例覆盖缺失 fr4_eq、已有 copper 内容、已有两材料顺序/计数/全部内容、大小写敏感、精确 GAMG 合同及无 max_iter、np1/np2/repeat 参数验证；4 个材料期望用例覆盖仅 regions、regions 去重、layer material 优先、非 board 排除与请求 parts 纳入。其外部 CAD 子进程替身属于既有单元测试，本卡未新增替身或修改测试。
- `test_real_case_thermal.py::run_synthetic(kind, source, make_params, inspect)` 的真实调用来自 assembly 脚本末尾：`run_synthetic("assembly", source_root(), assembly_params, inspect_assembly)`。readiness 在造夹具前检查；TemporaryDirectory 原生命周期保留；发现 MPI 后 nps=[1,2]，repeat=2，调用 `run_item(kind, params, out_root, nps, repeat, source_root)`，保留原 run_record、result 校验和 inspect。
- real_case_e2e CMake 使用 `chipcae_auto_tests(PREFIX realcase_ LABELS "integration;numerical;vv" TIMEOUT 1800)`，unit 去 numerical 标签；自动收集器对 Python 退出 77 使用 SKIP_RETURN_CODE=77。导入器、预览器、求解器环境由 ECAD/目标/HDF5 条件注入，STEP 生成器由 sp4_step_fixtures 目标注入。没有改注册或超时。
- M3 的 `solve_fvm_thermal` 来自 solvers/fvm，`solve_fvm_elastic` 来自 solvers/fvm/elastic，依赖 PETSc/MFEM 对应后端；`solve_fvm_default_amg` 在 tests/solve 由 `_solve_backend` 和 chipcae_fvm 条件注册；`fvm_fvm_case_e2e` 由 integration/fvm_case_e2e 自动收集，完整执行环境依赖 ECAD、MFEM、MPI、HDF5。四项均按原注册，不扩展力学校验。

## 保持的断言和比较算法（读码；实测原值另表）

| 项目 | 原合同与本卡处理 |
|---|---|
| 装配三轮 | 每轮独立 CTest Passed、exit=0；无 SKIP/NEEDS-ATTENTION；record.verdict=pass、needs_attention=[]；缺证不通过 |
| 检查值 | C1–C10、A1–A3 必须是布尔 True，warpage 就绪时 W1/W2/W4 也须 True；保留 notes、null、False 原值 |
| C7 | np1_r1 与 np1_r2 的 digest 必须完全相同；缺任一重复不能通过；附 digest 摘要 |
| C8 | 必须有 np2；每个串行重复分别对 np2_r1 核对网格 SHA、partitions=[1]/[2]、T_max 和适用的 warpage_pv；非零串行量 abs(parallel-serial)/abs(serial)<=1e-8；双零沿原实现通过，串行零而并行非零为未定义、不通过 |
| 材料 | 原材料温度表只按既有规则截取；已有 ID 不重复、不替换；只追加缺失项；区域与材料期望不改 |
| 几何 | lid/stiffener 均须存在；读 footprint.box，无 polygon；材料含 copper/fr4_eq；cut 单元数为 0；welded_interfaces 为整数 |
| A2 | 原样 `set(expected) <= present`；material_id 必须为合法一基索引；记录 stack SHA、区域和实际材料集合 |
| W4 | 就绪时原入口必须实际执行均匀 T_ref 辅助求解；warpage_pv==0，hex/cut 的每项位移均为 0；未到达则未验证 |
| 求解与门 | rtol=1e-12；max_iter 未显式设置；保留 thermal.cpp 残差守卫、重复门、PARALLEL_RTOL=1e-8、energy_imbalance=1e-9、synthetic_noncut_warpage_rtol=0.05；TIMEOUT、SKIP 条件均未动 |
| A/P1 状态 | 按测试全名并集比较；Passed 变 Failed/Skipped/NotRun、旧名消失、新名非 Passed 均算退化；保留既有红、跳过、超时与缺注册；只有实跑 Passed 计通过 |
| 归属 | 驱动/夹具 INT，导入 M1，网格 M2，求解 M3，线性收敛 M3-LS，环境/资源 INFRA；按首错位置给依据，不据单侧失败推断 P1 因果 |

## 隔离、资源与归档方法

三个新 detached worktree 分别固定 A/P1/M，报告工作树独立。初始 build 目录均为空；每端前后保存 HEAD 与 `git status --porcelain=v1`，全程设置 PYTHONDONTWRITEBYTECODE=1。通过 full-ctest-env.sh 输出恢复环境；关键 CMake 有效值及选定环境归一化比较保存为 configuration-comparison.json、environment-comparison.json。没有把环境一致性等同于全部数值行为一致。

构建与测试均用普通 `cmake`、`ctest`、`ninja`、`make` 名称，PATH 中 shim 位于最前；共享队列和 -j2 限制保留。shim 自带 ccache 编译器启动器；未复用任何 CMake 构建目录或已存在的验收二进制、运行输出。编译器缓存由共享 shim 默认管理，不当作新构建目录的数值证据。

每次构建/测试/辅助求解前保存 UTC、MemAvailable(kB)、一分钟 load。MemAvailable<4194304 kB 或 load>6 时每 30 秒记录 deferred.jsonl，达标后才启动命令。每个测试轮有独立仓库外 TMPDIR。监测 /proc 子进程树，250 ms 采样每进程 RSS；若实际子进程超过 4096 MiB，终止该实跑并记录 PID/RSS，保留排队命令。报告将采样峰值与 GNU time 的 ru_maxrss 明确区分；轮次统计不作为性能门。

仓库外 sitecustomize 用 `sys.setprofile` 观察 tempfile.py 中 `TemporaryDirectory.cleanup` 的 call 入口，对 chipcae-realcase-e2e-* 临时树同步 copytree，完成后继续原函数；不替换函数、参数、返回值或异常。归档包括当时已存在的输入、stack、材料、case/profile、run_record、result、manifest、摘要、事件及 stdout/stderr，SHA256.json 逐文件索引。采集失败记 collector.jsonl；未生成文件不回填。正常退出、故意抛异常两种自检均完整复制含 NUL 字节的嵌套文件，且原目录随后消失（collector-selfcheck/PASS）。标签轮与专跑使用同一采集钩子。没有辅助复跑原入口来替代 CTest。

## 固定身份（实测）

| 角色 | 完整 SHA |
|---|---|
| 报告起始 HEAD | `eb3ae747cc2cad38bbeafccd100e2fe30562d5fc` |
| P2 #477 | `4c9b1aa3bed903e05b5f654538fa32188033c2b5` |
| A | `3785413d42c53e312fdd984d6f38952a2bf049f2` |
| P1 | `4e048294db17e0de48293ada7cc6fb550c805ff6` |
| M | `08d5f80525ba4a7169e9c56f2fa49721de869498` |
| 历史 H | `0b975188babe4a21d5004570358cca0da7b7f010` |

开工实际刷新 origin/main 后固定 M，第二次留档 fetch 确认相同；没有把规划值直接当成 M。P1 恰一父且等于 A；P2→A、P1→H→M、P1→M 的祖先检查 exit=0；A..H=11、P1..H=10。H 只是历史定位，不能充当单因素 P1 或本次 M。

`git rev-parse '0b975188babe4a21d5004570358cca0da7b7f010^{commit}'` → exit 0；`identity/H-object/{stdout,stderr}.log`。

`git merge-base --is-ancestor 4e048294db17e0de48293ada7cc6fb550c805ff6 08d5f80525ba4a7169e9c56f2fa49721de869498` → exit 0；`identity/P1-ancestor-M/{stdout,stderr}.log`。

`git rev-list --parents -1 4e048294db17e0de48293ada7cc6fb550c805ff6` → exit 0；`identity/check-0/{stdout,stderr}.log`。

`git merge-base --is-ancestor 4c9b1aa3bed903e05b5f654538fa32188033c2b5 3785413d42c53e312fdd984d6f38952a2bf049f2` → exit 0；`identity/check-1/{stdout,stderr}.log`。

`git merge-base --is-ancestor 4e048294db17e0de48293ada7cc6fb550c805ff6 0b975188babe4a21d5004570358cca0da7b7f010` → exit 0；`identity/check-2/{stdout,stderr}.log`。

`git merge-base --is-ancestor 0b975188babe4a21d5004570358cca0da7b7f010 08d5f80525ba4a7169e9c56f2fa49721de869498` → exit 0；`identity/check-3/{stdout,stderr}.log`。

`git log '--format=%H %P %s' 3785413d42c53e312fdd984d6f38952a2bf049f2..4e048294db17e0de48293ada7cc6fb550c805ff6` → exit 0；`identity/check-4/{stdout,stderr}.log`。

`git diff --stat 3785413d42c53e312fdd984d6f38952a2bf049f2 4e048294db17e0de48293ada7cc6fb550c805ff6` → exit 0；`identity/check-5/{stdout,stderr}.log`。

`git diff 3785413d42c53e312fdd984d6f38952a2bf049f2 4e048294db17e0de48293ada7cc6fb550c805ff6` → exit 0；`identity/check-6/{stdout,stderr}.log`。

`git rev-list --count 3785413d42c53e312fdd984d6f38952a2bf049f2..0b975188babe4a21d5004570358cca0da7b7f010` → exit 0；`identity/check-7/{stdout,stderr}.log`。

`git rev-list --count 4e048294db17e0de48293ada7cc6fb550c805ff6..0b975188babe4a21d5004570358cca0da7b7f010` → exit 0；`identity/check-8/{stdout,stderr}.log`。

`git fetch origin main` → exit 0；`identity/fetch/{stdout,stderr}.log`。

A..P1 完整提交展开：

```text
4e048294db17e0de48293ada7cc6fb550c805ff6 3785413d42c53e312fdd984d6f38952a2bf049f2 vv: v-int-real-case-assembly-e2e-unblock：合成装配 E2E 的三处测试侧阻塞一次修完（重复 copper、仅 (v-int-real-case-assembly-e2e-unblock) (#483)
```

逐文件统计：

```text
 .../real_case_e2e/test_real_case_assembly.py       |   3 +
 .../real_case_e2e/test_real_case_unit.py           | 137 +++++++++++++++++++++
 tools/vv/real_case_e2e.py                          |   5 +-
 3 files changed, 144 insertions(+), 1 deletion(-)
```

旧简报验收第 6 条原文（引用；仅本条，不沿用第 10 条冲突口径）：

> 6. **门与期望未动（静态）**：`git diff <P1 合入前的 origin/main 提交>...<确认树头> --stat` 列出 P1 带来的全部文件；`git diff <P1 合入前的 origin/main 提交>...<确认树头> | grep -E '^[-+].*(rtol|max_iter|PARALLEL_RTOL|energy_imbalance|synthetic_noncut_warpage_rtol|TIMEOUT|SKIP|xfail)'` 的输出逐行解释（预期只有 test_real_case_assembly.py 里 linear 键（gamg、rtol 1e-12）一处与单元用例，rtol 数值仍为 1e-12，max_iter 不出现），命令与输出写入证据说明。

本次门相关差异原文：

```diff
+            "linear": {"preconditioner": "gamg", "rtol": 1e-12},
+        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
+        self.assertNotIn("max_iter", params["linear"])
+        self.assertEqual(params.get("linear"), {"preconditioner": "gamg", "rtol": 1e-12})
```

第一行是 P1 的显式 GAMG 请求，rtol 数值不变；第二、四行是同一合同的单元断言；第三行断言 max_iter 不存在，不是增加迭代上限。其余门没有增删。完整差异见文末及 `identity/check-6/stdout.log`。

## 有效环境、构建与命令（实测）

实测共同工具链：GCC/G++ 14.2.0，CMake/CTest 4.5.0，Ninja 1.12.1，Open MPI 5.0.11，MFEM 4.10.0（PETSc enabled）、PETSc 3.26.1（Hypre enabled），求解器 HDF5 1.14.6 / Parallel ON；Python 3.12.16、h5py 3.16.0（其自身链接 HDF5 2.0.0）、NumPy 2.5.5。两个 HDF5 版本来自不同运行库，均按实际记录，不混称。OCCT 为配置指向的 7.6 安装，Expat 源 pin R_2_10_0。

工具版本与依赖原文见各端 toolchain、versions-*、hdf5-config、dependencies 和 ldd。选定环境不含令牌等无关父进程变量，完整 CMakeCache 位于各端 build/CMakeCache.txt；配置时快照是 CMakeCache.snapshot.txt。

| 项目 | 值 |
|---|---|
| `CMAKE_BUILD_TYPE` | `Release` |
| `CMAKE_C_COMPILER` | `/usr/bin/cc` |
| `CMAKE_CXX_COMPILER` | `/usr/bin/c++` |
| `CMAKE_C_COMPILER_LAUNCHER` | `ccache` |
| `CMAKE_CXX_COMPILER_LAUNCHER` | `ccache` |
| `CHIPCAE_ENABLE_HDF5` | `ON` |
| `CHIPCAE_ENABLE_PETSC` | `ON` |
| `CHIPCAE_ENABLE_MFEM` | `ON` |
| `CHIPCAE_ENABLE_ECAD` | `ON` |
| `CHIPCAE_ENABLE_MPI` | `ON` |
| `CHIPCAE_ENABLE_OCCT` | `ON` |
| `CMAKE_PREFIX_PATH` | `/workspace/deps/jsoncons;/workspace/hdf5-mpi;/workspace/tools/env` |
| `HDF5_DIR` | `/workspace/hdf5-mpi/cmake` |
| `MFEM_DIR` | `/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib/cmake/mfem` |
| `PETSC_DIR` | `/workspace/prototypes/p1-mfem-thinlayer/deps/petsc` |
| `OpenCASCADE_DIR` | `/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu/cmake/opencascade` |
| `MPI_CXX_COMPILER` | `/workspace/tools/env/bin/mpicxx` |
| `MPIEXEC_EXECUTABLE` | `/workspace/tools/env/bin/mpiexec` |
| `CHIPCAE_REGION_UNION_CONVEX_REFERENCE` | `/workspace/tasks/diag-fvm-base-dm/baselines.json` |
| `CHIPCAE_REGION_UNION_COMPARISON_BASE` | `881b6188493896b1583553aa7e378a540257c8b3` |

A/P1 全量 cache 归一化差异见 cache-comparison-full.json：编译器及 MPI compiler 的缓存类型 STRING/FILEPATH 与 UNINITIALIZED、两个 PETSC_LIBRARY_* 的 ADVANCED 标记；有效路径/值不变。所选全部环境值归一化一致。

环境恢复命令（每端分别执行，随后加 PYTHONDONTWRITEBYTECODE=1、OMP_NUM_THREADS=2、OPENBLAS_NUM_THREADS=1、OMP_PROC_BIND=false、OpenMPI root 显式许可及仓库外观察钩子）：

```bash
/workspace/tasks/full-ctest-env.sh /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build /workspace/briefs/vv-int-hrv-p1-isolation.md
```

`A/env-exports.sh`（用户名已脱敏）：

```bash
export CMAKE_PREFIX_PATH=/workspace/deps/jsoncons:/workspace/hdf5-mpi:/workspace/tools/env
export LIBRARY_PATH=/workspace/tools/env/lib:/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu:/workspace/prototypes/p1-mfem-thinlayer/deps/petsc/lib:/workspace/hdf5-mpi/lib
export LD_LIBRARY_PATH=/workspace/hdf5-mpi/lib:/workspace/tools/env/lib:/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib:/workspace/deps/istepcli-occt76/usr/lib:/workspace/prototypes/p1-mfem-thinlayer/deps/petsc/lib:/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu:/workspace/hdf5-serial/lib
export PATH=/workspace/tasks/shim:/workspace/tools/env/bin:"$PATH"
```

展开配置命令：

```bash
cmake -S /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/src -B /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=/usr/bin/cc -DCMAKE_CXX_COMPILER=/usr/bin/c++ -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_PETSC=ON -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_OCCT=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON -DMFEM_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib/cmake/mfem -DPETSC_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/petsc -DCMAKE_MODULE_PATH=/workspace/petsc-finders -DHDF5_DIR=/workspace/hdf5-mpi/cmake -DOpenCASCADE_DIR=/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu/cmake/opencascade '-DCMAKE_PREFIX_PATH=/workspace/deps/jsoncons;/workspace/hdf5-mpi;/workspace/tools/env' -DCHIPCAE_REGION_UNION_CONVEX_REFERENCE=/workspace/tasks/diag-fvm-base-dm/baselines.json -DCHIPCAE_REGION_UNION_COMPARISON_BASE=881b6188493896b1583553aa7e378a540257c8b3 -DMPI_CXX_COMPILER=/workspace/tools/env/bin/mpicxx -DMPIEXEC_EXECUTABLE=/workspace/tools/env/bin/mpiexec
```

完整命令：

```bash
cmake -S /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/src -B /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=/usr/bin/cc -DCMAKE_CXX_COMPILER=/usr/bin/c++ -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_PETSC=ON -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_OCCT=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON -DMFEM_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib/cmake/mfem -DPETSC_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/petsc -DCMAKE_MODULE_PATH=/workspace/petsc-finders -DHDF5_DIR=/workspace/hdf5-mpi/cmake -DOpenCASCADE_DIR=/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu/cmake/opencascade '-DCMAKE_PREFIX_PATH=/workspace/deps/jsoncons;/workspace/hdf5-mpi;/workspace/tools/env' -DMPI_CXX_COMPILER=/workspace/tools/env/bin/mpicxx -DMPIEXEC_EXECUTABLE=/workspace/tools/env/bin/mpiexec
```

A/configure-attempt1：exit=1；墙钟=11.219s；采样单进程峰值=35.426 MiB；采样进程树峰值=80.301 MiB；超限记录=[]。日志 `A/configure-attempt1/stdout.log`、`stderr.log`、`result.json`。

GNU time 未启用；仅有 /proc 采样峰值，不能保证捕获瞬时峰值（证据缺口）。

A/configure：exit=0；墙钟=11.790s；采样单进程峰值=77.570 MiB；采样进程树峰值=80.898 MiB；超限记录=[]。日志 `A/configure/stdout.log`、`stderr.log`、`result.json`。

GNU time 未启用；仅有 /proc 采样峰值，不能保证捕获瞬时峰值（证据缺口）。

完整命令：

```bash
cmake --build /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build --target chipcae-import chipcae-preview chipcae-solve sp4_step_fixtures fvm_case_loader_probe --parallel 2
```

A/build：exit=0；墙钟=249.519s；采样单进程峰值=1172.422 MiB；采样进程树峰值=2066.934 MiB；超限记录=[]。日志 `A/build/stdout.log`、`stderr.log`、`result.json`。

GNU time 未启用；仅有 /proc 采样峰值，不能保证捕获瞬时峰值（证据缺口）。

完整命令：

```bash
cmake --build /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build --target chipcae_test_product_cli chipcae_test_fvm_thermal chipcae_test_fvm_elastic --parallel 2
```

A/build-support：exit=0；墙钟=16.712s；采样单进程峰值=394.188 MiB；采样进程树峰值=761.734 MiB；超限记录=[]。日志 `A/build-support/stdout.log`、`stderr.log`、`result.json`。

GNU time 最大 RSS=397.81640625 MiB（`A/build-support/time.txt`）。

完整命令：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -L vv -E '^realcase_real_case_(thermal|warpage)$' --output-on-failure -j2
```

A/vv：exit=8；墙钟=186.367s；采样单进程峰值=932.602 MiB；采样进程树峰值=1099.750 MiB；超限记录=[]。日志 `A/vv/stdout.log`、`stderr.log`、`result.json`。

GNU time 最大 RSS=932.6015625 MiB（`A/vv/time.txt`）。

完整命令：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -R '^realcase_real_case_unit$' --output-on-failure -j1
```

A/unit：exit=0；墙钟=51.623s；采样单进程峰值=71.363 MiB；采样进程树峰值=147.609 MiB；超限记录=[]。日志 `A/unit/stdout.log`、`stderr.log`、`result.json`。

GNU time 最大 RSS=71.4921875 MiB（`A/unit/time.txt`）。

完整命令：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -R '^realcase_real_case_assembly$' -V -j1
```

A/assembly-1：exit=8；墙钟=0.519s；采样单进程峰值=29.723 MiB；采样进程树峰值=80.516 MiB；超限记录=[]。日志 `A/assembly-1/stdout.log`、`stderr.log`、`result.json`。

GNU time 最大 RSS=42.28515625 MiB（`A/assembly-1/time.txt`）。

完整命令：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -R '^realcase_real_case_assembly$' -V -j1
```

A/assembly-2：exit=8；墙钟=0.518s；采样单进程峰值=1.387 MiB；采样进程树峰值=1.387 MiB；超限记录=[]。日志 `A/assembly-2/stdout.log`、`stderr.log`、`result.json`。

GNU time 最大 RSS=42.6796875 MiB（`A/assembly-2/time.txt`）。

完整命令：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -R '^realcase_real_case_assembly$' -V -j1
```

A/assembly-3：exit=8；墙钟=0.518s；采样单进程峰值=1.453 MiB；采样进程树峰值=1.453 MiB；超限记录=[]。日志 `A/assembly-3/stdout.log`、`stderr.log`、`result.json`。

GNU time 最大 RSS=42.859375 MiB（`A/assembly-3/time.txt`）。

完整命令：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$' --output-on-failure -j1
```

A/m3：exit=0；墙钟=462.411s；采样单进程峰值=1110.152 MiB；采样进程树峰值=2144.176 MiB；超限记录=[]。日志 `A/m3/stdout.log`、`stderr.log`、`result.json`。

GNU time 最大 RSS=1111.47265625 MiB（`A/m3/time.txt`）。

```bash
/workspace/tasks/full-ctest-env.sh /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build /workspace/briefs/vv-int-hrv-p1-isolation.md
```

`P1/env-exports.sh`（用户名已脱敏）：

```bash
export CMAKE_PREFIX_PATH=/workspace/deps/jsoncons:/workspace/hdf5-mpi:/workspace/tools/env
export LIBRARY_PATH=/workspace/tools/env/lib:/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu:/workspace/prototypes/p1-mfem-thinlayer/deps/petsc/lib:/workspace/hdf5-mpi/lib
export LD_LIBRARY_PATH=/workspace/hdf5-mpi/lib:/workspace/tools/env/lib:/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib:/workspace/deps/istepcli-occt76/usr/lib:/workspace/prototypes/p1-mfem-thinlayer/deps/petsc/lib:/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu:/workspace/hdf5-serial/lib
export PATH=/workspace/tasks/shim:/workspace/tools/env/bin:"$PATH"
```

展开配置命令：

```bash
cmake -S /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/src -B /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=/usr/bin/cc -DCMAKE_CXX_COMPILER=/usr/bin/c++ -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_PETSC=ON -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_OCCT=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON -DMFEM_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib/cmake/mfem -DPETSC_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/petsc -DCMAKE_MODULE_PATH=/workspace/petsc-finders -DHDF5_DIR=/workspace/hdf5-mpi/cmake -DOpenCASCADE_DIR=/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu/cmake/opencascade '-DCMAKE_PREFIX_PATH=/workspace/deps/jsoncons;/workspace/hdf5-mpi;/workspace/tools/env' -DCHIPCAE_REGION_UNION_CONVEX_REFERENCE=/workspace/tasks/diag-fvm-base-dm/baselines.json -DCHIPCAE_REGION_UNION_COMPARISON_BASE=881b6188493896b1583553aa7e378a540257c8b3 -DMPI_CXX_COMPILER=/workspace/tools/env/bin/mpicxx -DMPIEXEC_EXECUTABLE=/workspace/tools/env/bin/mpiexec
```

P1/configure：exit=0；墙钟=17.831s；采样单进程峰值=83.164 MiB；采样进程树峰值=86.496 MiB；超限记录=[]。日志 `P1/configure/stdout.log`、`stderr.log`、`result.json`。

GNU time 未启用；仅有 /proc 采样峰值，不能保证捕获瞬时峰值（证据缺口）。

完整命令：

```bash
cmake --build /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build --target chipcae-import chipcae-preview chipcae-solve sp4_step_fixtures fvm_case_loader_probe chipcae_test_product_cli chipcae_test_fvm_thermal chipcae_test_fvm_elastic --parallel 2
```

P1/build：exit=0；墙钟=236.795s；采样单进程峰值=1168.535 MiB；采样进程树峰值=2076.242 MiB；超限记录=[]。日志 `P1/build/stdout.log`、`stderr.log`、`result.json`。

GNU time 最大 RSS=1172.58984375 MiB（`P1/build/time.txt`）。

```bash
/workspace/tasks/full-ctest-env.sh /workspace/tasks/vv-int-hrv-p1-isolation-evidence/M/build /workspace/briefs/vv-int-hrv-p1-isolation.md
```

`M/env-exports.sh`（用户名已脱敏）：

```bash
export CMAKE_PREFIX_PATH=/workspace/deps/jsoncons:/workspace/hdf5-mpi:/workspace/tools/env
export LIBRARY_PATH=/workspace/tools/env/lib:/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu:/workspace/prototypes/p1-mfem-thinlayer/deps/petsc/lib:/workspace/hdf5-mpi/lib
export LD_LIBRARY_PATH=/workspace/hdf5-mpi/lib:/workspace/tools/env/lib:/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib:/workspace/deps/istepcli-occt76/usr/lib:/workspace/prototypes/p1-mfem-thinlayer/deps/petsc/lib:/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu:/workspace/hdf5-serial/lib
export PATH=/workspace/tasks/shim:/workspace/tools/env/bin:"$PATH"
```

展开配置命令：

```bash
cmake -S /workspace/tasks/vv-int-hrv-p1-isolation-evidence/M/src -B /workspace/tasks/vv-int-hrv-p1-isolation-evidence/M/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=/usr/bin/cc -DCMAKE_CXX_COMPILER=/usr/bin/c++ -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_PETSC=ON -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_ENABLE_ECAD=ON -DCHIPCAE_ENABLE_OCCT=ON -DCHIPCAE_ASSEMBLY_GEOMETRY_AVAILABLE=ON -DMFEM_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/mfem/lib/cmake/mfem -DPETSC_DIR=/workspace/prototypes/p1-mfem-thinlayer/deps/petsc -DCMAKE_MODULE_PATH=/workspace/petsc-finders -DHDF5_DIR=/workspace/hdf5-mpi/cmake -DOpenCASCADE_DIR=/workspace/deps/istepcli-occt76/usr/lib/x86_64-linux-gnu/cmake/opencascade '-DCMAKE_PREFIX_PATH=/workspace/deps/jsoncons;/workspace/hdf5-mpi;/workspace/tools/env' -DCHIPCAE_REGION_UNION_CONVEX_REFERENCE=/workspace/tasks/diag-fvm-base-dm/baselines.json -DCHIPCAE_REGION_UNION_COMPARISON_BASE=881b6188493896b1583553aa7e378a540257c8b3 -DMPI_CXX_COMPILER=/workspace/tools/env/bin/mpicxx -DMPIEXEC_EXECUTABLE=/workspace/tools/env/bin/mpiexec
```

M/configure：exit=0；墙钟=20.722s；采样单进程峰值=88.648 MiB；采样进程树峰值=93.605 MiB；超限记录=[]。日志 `M/configure/stdout.log`、`stderr.log`、`result.json`。

GNU time 最大 RSS=88.9921875 MiB（`M/configure/time.txt`）。

完整命令：

```bash
cmake --build /workspace/tasks/vv-int-hrv-p1-isolation-evidence/M/build --target chipcae-import chipcae-preview chipcae-solve sp4_step_fixtures --parallel 2
```

M/build：exit=0；墙钟=237.479s；采样单进程峰值=1174.297 MiB；采样进程树峰值=2052.156 MiB；超限记录=[]。日志 `M/build/stdout.log`、`stderr.log`、`result.json`。

GNU time 最大 RSS=1175.80078125 MiB（`M/build/time.txt`）。

未启动的计划执行命令（退出码均为“未运行”，不以 shell 的其它退出码代替）：

P1/vv：未运行；首因：用户越界停止规则。

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -L vv -E '^realcase_real_case_(thermal|warpage)$' --output-on-failure -j2
```

P1/unit：未运行；首因：用户越界停止规则。

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -R '^realcase_real_case_unit$' --output-on-failure -j1
```

P1/assembly-1：未运行；首因：用户越界停止规则。

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -R '^realcase_real_case_assembly$' -V -j1
```

P1/assembly-2：未运行；首因：用户越界停止规则。

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -R '^realcase_real_case_assembly$' -V -j1
```

P1/assembly-3：未运行；首因：用户越界停止规则。

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -R '^realcase_real_case_assembly$' -V -j1
```

P1/m3：未运行；首因：用户越界停止规则。

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$' --output-on-failure -j1
```

M/assembly-1：未运行；首因：用户越界停止规则。

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/M/build -R '^realcase_real_case_assembly$' -V -j1
```

M/assembly-2：未运行；首因：用户越界停止规则。

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/M/build -R '^realcase_real_case_assembly$' -V -j1
```

M/assembly-3：未运行；首因：用户越界停止规则。

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/M/build -R '^realcase_real_case_assembly$' -V -j1
```

## 注册原文（实测）

`A/list-vv-postbuild`：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -N -L vv
```

```text
Test project /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build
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

`A/list-vv-filtered-postbuild`：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -N -L vv -E '^realcase_real_case_(thermal|warpage)$'
```

```text
Test project /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build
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

`A/list-unit-assembly-postbuild`：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -N -R '^realcase_real_case_(unit|assembly)$'
```

```text
Test project /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build
  Test #460: realcase_real_case_assembly
  Test #462: realcase_real_case_unit

Total Tests: 2
```

`A/list-m3-postbuild`：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build -N -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$'
```

```text
Test project /workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/build
  Test  #50: solve_fvm_thermal
  Test  #55: solve_fvm_elastic
  Test #306: solve_fvm_default_amg
  Test #404: fvm_fvm_case_e2e

Total Tests: 4
```

注册精确集合断言：`A/registration-PASS`；初次构建前的 -N 输出亦完整保留于同名无 postbuild 后缀目录，缺二进制提示只作当时发现情况，不计测试执行。

`P1/list-vv-postbuild`：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -N -L vv
```

```text
Test project /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build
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

`P1/list-vv-filtered-postbuild`：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -N -L vv -E '^realcase_real_case_(thermal|warpage)$'
```

```text
Test project /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build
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

`P1/list-unit-assembly-postbuild`：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -N -R '^realcase_real_case_(unit|assembly)$'
```

```text
Test project /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build
  Test #460: realcase_real_case_assembly
  Test #462: realcase_real_case_unit

Total Tests: 2
```

`P1/list-m3-postbuild`：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build -N -R '^(solve_fvm_default_amg|solve_fvm_thermal|solve_fvm_elastic|fvm_fvm_case_e2e)$'
```

```text
Test project /workspace/tasks/vv-int-hrv-p1-isolation-evidence/P1/build
  Test  #50: solve_fvm_thermal
  Test  #55: solve_fvm_elastic
  Test #306: solve_fvm_default_amg
  Test #404: fvm_fvm_case_e2e

Total Tests: 4
```

注册精确集合断言：`P1/registration-PASS`；初次构建前的 -N 输出亦完整保留于同名无 postbuild 后缀目录，缺二进制提示只作当时发现情况，不计测试执行。

`M/list-assembly-postbuild`：

```bash
ctest --test-dir /workspace/tasks/vv-int-hrv-p1-isolation-evidence/M/build -N -R '^realcase_real_case_assembly$'
```

```text
Test project /workspace/tasks/vv-int-hrv-p1-isolation-evidence/M/build
  Test #468: realcase_real_case_assembly

Total Tests: 1
```

注册精确集合断言：`M/registration-PASS`；初次构建前的 -N 输出亦完整保留于同名无 postbuild 后缀目录，缺二进制提示只作当时发现情况，不计测试执行。

## A/P1 按测试全名并集比较（实测状态；缺实跑明确记 NotRun）

| 测试全名 | A | P1 | 变化 | 日志定位 | 归属及依据 |
|---|---|---|---|---|---|
| `bimetal_fem_vem_timoshenko` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:34`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `bimetal_timoshenko` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:30`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `cutbim_cut_bimetal` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:50`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `error_report_residual_multiplicative` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:22`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `error_report_sidecar_negative` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:28`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `f1130_uncut_cli_e2e` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:36`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `f1130_uncut_cli_records` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:38`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `field_compare_fem_fvm` | Failed | NotRun | 待比较（缺实跑） | `A/vv/stdout.log:52`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `field_compare_outline_bbox` | Skipped | NotRun | 待比较（缺实跑） | `A/vv/stdout.log:66`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `field_compare_ranks` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:68`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `field_compare_unit` | Failed | NotRun | 待比较（缺实跑） | `A/vv/stdout.log:74`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `fvm_fvm_case_e2e` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/m3/stdout.log:9`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `gci_ref_closed_form_vs_iterative` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:10`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `gci_ref_failure_branches` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:20`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `gci_ref_literature` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:8`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `gci_ref_p_gates_b156159f` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:16`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `gci_ref_poisson_mms` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:14`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `gci_ref_power_law_mms` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:12`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `odbcli_odbpp_cli_e2e` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:72`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `real_case_crosscheck_cli` | Failed | NotRun | 待比较（缺实跑） | `A/vv/stdout.log:180`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `real_case_crosscheck_gci` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:131`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `realcase_real_case_assembly` | Failed | NotRun | 待比较（缺实跑） | `A/vv/stdout.log:133`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `realcase_real_case_unit` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:243`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `solve_fvm_default_amg` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/m3/stdout.log:7`；`未执行` | M3（FVM 既有注册） |
| `solve_fvm_elastic` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/m3/stdout.log:5`；`未执行` | M3（FVM 既有注册） |
| `solve_fvm_thermal` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/m3/stdout.log:3`；`未执行` | M3（FVM 既有注册） |
| `synth_board_gen_errors` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:240`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `synth_board_gen_geometry` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:236`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `synth_board_gen_import_readback` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:242`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `synth_board_gen_params_table` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:238`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vv_ctest_skip_audit_unit` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:18`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vv_f1130_rehearsal_unit` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:4`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vv_fvm_warpage_scheme_a_unit` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:70`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vv_mac_highmem_accept_unit` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:24`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vv_n21_ci_ledger_unit` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:6`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vv_q2ref_cli` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:40`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vv_q2ref_mesh_errors` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:42`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vv_q2ref_point_exact` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:44`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vv_q2ref_richardson_dual` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:46`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vv_q2ref_same_point_pv` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:48`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vvccx_reference_json` | Passed | NotRun | 形式退化（P1未运行，不能归因） | `A/vv/stdout.log:26`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `vvccx_regen_l1` | Skipped | NotRun | 待比较（缺实跑） | `A/vv/stdout.log:32`；`未执行` | INT（驱动/集成测试注册；根因须首错定位） |
| `realcase_real_case_thermal` | 未验证 | 未验证 | 真实板 kind，本卡不运行，未验证，不算通过 | 无执行日志 | INT / 本卡明确排除 |
| `realcase_real_case_warpage` | 未验证 | 未验证 | 真实板 kind，本卡不运行，未验证，不算通过 | 无执行日志 | INT / 本卡明确排除 |

### 新红/退化清单

- bimetal_fem_vem_timoshenko；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- bimetal_timoshenko；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- cutbim_cut_bimetal；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- error_report_residual_multiplicative；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- error_report_sidecar_negative；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- f1130_uncut_cli_e2e；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- f1130_uncut_cli_records；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- field_compare_ranks；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- fvm_fvm_case_e2e；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- gci_ref_closed_form_vs_iterative；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- gci_ref_failure_branches；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- gci_ref_literature；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- gci_ref_p_gates_b156159f；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- gci_ref_poisson_mms；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- gci_ref_power_law_mms；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- odbcli_odbpp_cli_e2e；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- real_case_crosscheck_gci；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- realcase_real_case_unit；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- solve_fvm_default_amg；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- solve_fvm_elastic；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- solve_fvm_thermal；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- synth_board_gen_errors；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- synth_board_gen_geometry；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- synth_board_gen_import_readback；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- synth_board_gen_params_table；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vv_ctest_skip_audit_unit；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vv_f1130_rehearsal_unit；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vv_fvm_warpage_scheme_a_unit；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vv_mac_highmem_accept_unit；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vv_n21_ci_ledger_unit；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vv_q2ref_cli；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vv_q2ref_mesh_errors；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vv_q2ref_point_exact；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vv_q2ref_richardson_dual；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vv_q2ref_same_point_pv；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。

- vvccx_reference_json；Passed；NotRun；未执行；P1 因越界停止规则未运行；无新增 Failed 的实测证据。


### 跳过清单

- A；field_compare_outline_bbox；A/vv/stdout.log:66；***Skipped   6.41 sec。

- A；vvccx_regen_l1；A/vv/stdout.log:32；***Skipped  39.06 sec。


### 未运行清单

- P1；bimetal_fem_vem_timoshenko；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；bimetal_timoshenko；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；cutbim_cut_bimetal；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；error_report_residual_multiplicative；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；error_report_sidecar_negative；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；f1130_uncut_cli_e2e；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；f1130_uncut_cli_records；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；field_compare_fem_fvm；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；field_compare_outline_bbox；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；field_compare_ranks；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；field_compare_unit；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；fvm_fvm_case_e2e；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；gci_ref_closed_form_vs_iterative；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；gci_ref_failure_branches；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；gci_ref_literature；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；gci_ref_p_gates_b156159f；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；gci_ref_poisson_mms；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；gci_ref_power_law_mms；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；odbcli_odbpp_cli_e2e；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；real_case_crosscheck_cli；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；real_case_crosscheck_gci；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；realcase_real_case_assembly；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；realcase_real_case_unit；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；solve_fvm_default_amg；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；solve_fvm_elastic；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；solve_fvm_thermal；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；synth_board_gen_errors；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；synth_board_gen_geometry；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；synth_board_gen_import_readback；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；synth_board_gen_params_table；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vv_ctest_skip_audit_unit；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vv_f1130_rehearsal_unit；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vv_fvm_warpage_scheme_a_unit；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vv_mac_highmem_accept_unit；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vv_n21_ci_ledger_unit；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vv_q2ref_cli；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vv_q2ref_mesh_errors；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vv_q2ref_point_exact；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vv_q2ref_richardson_dual；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vv_q2ref_same_point_pv；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vvccx_reference_json；未执行；执行被阻塞/未到达；详见偏离与首错。

- P1；vvccx_regen_l1；未执行；执行被阻塞/未到达；详见偏离与首错。

## 独立 M 装配回归（不加入 A/P1 比较）

| 轮次 | 状态 | CTest 退出码 | 日志 |
|---|---|---|---|
| M/assembly-1 | NotRun | 未到达 | `未执行` |
| M/assembly-2 | NotRun | 未到达 | `未执行` |
| M/assembly-3 | NotRun | 未到达 | `未执行` |
## 标签轮、三次装配专跑与独立 M 的逐轮检查

### A/vv

CTest exit=8；状态=Failed。

清理前材料夹具原值：

```json
[
  {
    "root": "/workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/archives/vv/chipcae-realcase-e2e-zelf8tk_-460403-1797483098072032516",
    "materials_sha256": "bfa358f395e335af7ee0a0fb36baf5577033c697c74bb4a50d197d179bc640e8",
    "material_ids": [
      "organic_eq",
      "sac305_ball_eq",
      "underfill",
      "silicon",
      "copper",
      "fr4_eq",
      "copper"
    ],
    "duplicate_ids": [
      "copper"
    ],
    "single_temperature_tables": true
  }
]
```

原始记录 `A/archives/vv/chipcae-realcase-e2e-zelf8tk_-460403-1797483098072032516/outputs/20261217_3785413/assembly/run_record.json`：

```json
{
  "exit_code": 2,
  "verdict": "fail",
  "notes": [
    "usage error: invalid or duplicate material id"
  ],
  "needs_attention": [],
  "checks": {
    "C1": null,
    "C2": null,
    "C3": null,
    "C4": null,
    "C5": null,
    "C6": null,
    "C7": null,
    "C8": null,
    "C9": null,
    "C10": true,
    "A1": null,
    "A2": null,
    "A3": null,
    "W1": null,
    "W2": null,
    "W4": null
  },
  "digests": {},
  "all_required_boolean_true": false,
  "C7_independent": false,
  "C8_independent": false,
  "stack_sha256": null,
  "regions": null,
  "parts_box_no_polygon": null,
  "both_parts_present": null,
  "solver": []
}
```

逐 np/重复收敛指标（None 为未到达或原事件未输出，不能据此补造 KSP reason）：

| np/重复 | 场 | 请求 PC | 事件实际 PC | 迭代 | final_residual（成功） | true_residual（失败） | KSP reason / 缺项原因 |
|---|---|---|---|---|---|---|---|
| np1_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r2 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r2 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np2_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np2_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| auxiliary/W4/np1_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| auxiliary/W4/np1_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
串行 digest 的组成摘要（完整 fields 哈希见 analysis.json）：

```json
{
  "run": "np1_r1",
  "record_digest": null,
  "recomputed_digest": null,
  "digest_summary": {},
  "summary": null,
  "mesh_sha256": null,
  "partitions": null
}
```

```json
{
  "run": "np1_r2",
  "record_digest": null,
  "recomputed_digest": null,
  "digest_summary": {},
  "summary": null,
  "mesh_sha256": null,
  "partitions": null
}
```

材料与 W4 原值：

```json
{}
```

每个串行重复对 np2_r1 的独立 C8 核对：

```json
[]
```

逐 np/重复的 manifest、summary、材料集合、合法一基 ID、cut 数、位移检查及事件原值见 `analysis.json` 的本轮 runs；原始事件与 case/profile 由 SHA256.json 定位。缺字段一律未到达，原因仍以原日志为准。

### A/assembly-1

CTest exit=8；状态=Failed。

清理前材料夹具原值：

```json
[
  {
    "root": "/workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/archives/assembly-1/chipcae-realcase-e2e-83fn286t-509661-1797483265253702227",
    "materials_sha256": "bfa358f395e335af7ee0a0fb36baf5577033c697c74bb4a50d197d179bc640e8",
    "material_ids": [
      "organic_eq",
      "sac305_ball_eq",
      "underfill",
      "silicon",
      "copper",
      "fr4_eq",
      "copper"
    ],
    "duplicate_ids": [
      "copper"
    ],
    "single_temperature_tables": true
  }
]
```

原始记录 `A/archives/assembly-1/chipcae-realcase-e2e-83fn286t-509661-1797483265253702227/outputs/20261217_3785413/assembly/run_record.json`：

```json
{
  "exit_code": 2,
  "verdict": "fail",
  "notes": [
    "usage error: invalid or duplicate material id"
  ],
  "needs_attention": [],
  "checks": {
    "C1": null,
    "C2": null,
    "C3": null,
    "C4": null,
    "C5": null,
    "C6": null,
    "C7": null,
    "C8": null,
    "C9": null,
    "C10": true,
    "A1": null,
    "A2": null,
    "A3": null,
    "W1": null,
    "W2": null,
    "W4": null
  },
  "digests": {},
  "all_required_boolean_true": false,
  "C7_independent": false,
  "C8_independent": false,
  "stack_sha256": null,
  "regions": null,
  "parts_box_no_polygon": null,
  "both_parts_present": null,
  "solver": []
}
```

逐 np/重复收敛指标（None 为未到达或原事件未输出，不能据此补造 KSP reason）：

| np/重复 | 场 | 请求 PC | 事件实际 PC | 迭代 | final_residual（成功） | true_residual（失败） | KSP reason / 缺项原因 |
|---|---|---|---|---|---|---|---|
| np1_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r2 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r2 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np2_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np2_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| auxiliary/W4/np1_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| auxiliary/W4/np1_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
串行 digest 的组成摘要（完整 fields 哈希见 analysis.json）：

```json
{
  "run": "np1_r1",
  "record_digest": null,
  "recomputed_digest": null,
  "digest_summary": {},
  "summary": null,
  "mesh_sha256": null,
  "partitions": null
}
```

```json
{
  "run": "np1_r2",
  "record_digest": null,
  "recomputed_digest": null,
  "digest_summary": {},
  "summary": null,
  "mesh_sha256": null,
  "partitions": null
}
```

材料与 W4 原值：

```json
{}
```

每个串行重复对 np2_r1 的独立 C8 核对：

```json
[]
```

逐 np/重复的 manifest、summary、材料集合、合法一基 ID、cut 数、位移检查及事件原值见 `analysis.json` 的本轮 runs；原始事件与 case/profile 由 SHA256.json 定位。缺字段一律未到达，原因仍以原日志为准。

### A/assembly-2

CTest exit=8；状态=Failed。

清理前材料夹具原值：

```json
[
  {
    "root": "/workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/archives/assembly-2/chipcae-realcase-e2e-41flued2-509806-1797483265718665307",
    "materials_sha256": "bfa358f395e335af7ee0a0fb36baf5577033c697c74bb4a50d197d179bc640e8",
    "material_ids": [
      "organic_eq",
      "sac305_ball_eq",
      "underfill",
      "silicon",
      "copper",
      "fr4_eq",
      "copper"
    ],
    "duplicate_ids": [
      "copper"
    ],
    "single_temperature_tables": true
  }
]
```

原始记录 `A/archives/assembly-2/chipcae-realcase-e2e-41flued2-509806-1797483265718665307/outputs/20261217_3785413/assembly/run_record.json`：

```json
{
  "exit_code": 2,
  "verdict": "fail",
  "notes": [
    "usage error: invalid or duplicate material id"
  ],
  "needs_attention": [],
  "checks": {
    "C1": null,
    "C2": null,
    "C3": null,
    "C4": null,
    "C5": null,
    "C6": null,
    "C7": null,
    "C8": null,
    "C9": null,
    "C10": true,
    "A1": null,
    "A2": null,
    "A3": null,
    "W1": null,
    "W2": null,
    "W4": null
  },
  "digests": {},
  "all_required_boolean_true": false,
  "C7_independent": false,
  "C8_independent": false,
  "stack_sha256": null,
  "regions": null,
  "parts_box_no_polygon": null,
  "both_parts_present": null,
  "solver": []
}
```

逐 np/重复收敛指标（None 为未到达或原事件未输出，不能据此补造 KSP reason）：

| np/重复 | 场 | 请求 PC | 事件实际 PC | 迭代 | final_residual（成功） | true_residual（失败） | KSP reason / 缺项原因 |
|---|---|---|---|---|---|---|---|
| np1_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r2 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r2 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np2_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np2_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| auxiliary/W4/np1_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| auxiliary/W4/np1_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
串行 digest 的组成摘要（完整 fields 哈希见 analysis.json）：

```json
{
  "run": "np1_r1",
  "record_digest": null,
  "recomputed_digest": null,
  "digest_summary": {},
  "summary": null,
  "mesh_sha256": null,
  "partitions": null
}
```

```json
{
  "run": "np1_r2",
  "record_digest": null,
  "recomputed_digest": null,
  "digest_summary": {},
  "summary": null,
  "mesh_sha256": null,
  "partitions": null
}
```

材料与 W4 原值：

```json
{}
```

每个串行重复对 np2_r1 的独立 C8 核对：

```json
[]
```

逐 np/重复的 manifest、summary、材料集合、合法一基 ID、cut 数、位移检查及事件原值见 `analysis.json` 的本轮 runs；原始事件与 case/profile 由 SHA256.json 定位。缺字段一律未到达，原因仍以原日志为准。

### A/assembly-3

CTest exit=8；状态=Failed。

清理前材料夹具原值：

```json
[
  {
    "root": "/workspace/tasks/vv-int-hrv-p1-isolation-evidence/A/archives/assembly-3/chipcae-realcase-e2e-6f8h5vj0-509920-1797483266240601522",
    "materials_sha256": "bfa358f395e335af7ee0a0fb36baf5577033c697c74bb4a50d197d179bc640e8",
    "material_ids": [
      "organic_eq",
      "sac305_ball_eq",
      "underfill",
      "silicon",
      "copper",
      "fr4_eq",
      "copper"
    ],
    "duplicate_ids": [
      "copper"
    ],
    "single_temperature_tables": true
  }
]
```

原始记录 `A/archives/assembly-3/chipcae-realcase-e2e-6f8h5vj0-509920-1797483266240601522/outputs/20261217_3785413/assembly/run_record.json`：

```json
{
  "exit_code": 2,
  "verdict": "fail",
  "notes": [
    "usage error: invalid or duplicate material id"
  ],
  "needs_attention": [],
  "checks": {
    "C1": null,
    "C2": null,
    "C3": null,
    "C4": null,
    "C5": null,
    "C6": null,
    "C7": null,
    "C8": null,
    "C9": null,
    "C10": true,
    "A1": null,
    "A2": null,
    "A3": null,
    "W1": null,
    "W2": null,
    "W4": null
  },
  "digests": {},
  "all_required_boolean_true": false,
  "C7_independent": false,
  "C8_independent": false,
  "stack_sha256": null,
  "regions": null,
  "parts_box_no_polygon": null,
  "both_parts_present": null,
  "solver": []
}
```

逐 np/重复收敛指标（None 为未到达或原事件未输出，不能据此补造 KSP reason）：

| np/重复 | 场 | 请求 PC | 事件实际 PC | 迭代 | final_residual（成功） | true_residual（失败） | KSP reason / 缺项原因 |
|---|---|---|---|---|---|---|---|
| np1_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r2 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np1_r2 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np2_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| np2_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| auxiliary/W4/np1_r1 | thermal | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
| auxiliary/W4/np1_r1 | elastic | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 | 未到达 |
串行 digest 的组成摘要（完整 fields 哈希见 analysis.json）：

```json
{
  "run": "np1_r1",
  "record_digest": null,
  "recomputed_digest": null,
  "digest_summary": {},
  "summary": null,
  "mesh_sha256": null,
  "partitions": null
}
```

```json
{
  "run": "np1_r2",
  "record_digest": null,
  "recomputed_digest": null,
  "digest_summary": {},
  "summary": null,
  "mesh_sha256": null,
  "partitions": null
}
```

材料与 W4 原值：

```json
{}
```

每个串行重复对 np2_r1 的独立 C8 核对：

```json
[]
```

逐 np/重复的 manifest、summary、材料集合、合法一基 ID、cut 数、位移检查及事件原值见 `analysis.json` 的本轮 runs；原始事件与 case/profile 由 SHA256.json 定位。缺字段一律未到达，原因仍以原日志为准。

### P1/vv

CTest exit=未运行；状态=NotRun。

run_record、verdict、notes、needs_attention 未生成/未到达，不能作为 pass。C1–C10、A1–A3、W1/W2/W4 均未验证；np1_r1、np1_r2、np2_r1 的 digest、网格 SHA、分区、T_max、warpage_pv 未到达；热/力迭代、请求/实际 PC、KSP reason、final_residual/true_residual 未到达。首因见本轮 stdout.log 及偏离清单；没有回填缺记录。

### P1/assembly-1

CTest exit=未运行；状态=NotRun。

run_record、verdict、notes、needs_attention 未生成/未到达，不能作为 pass。C1–C10、A1–A3、W1/W2/W4 均未验证；np1_r1、np1_r2、np2_r1 的 digest、网格 SHA、分区、T_max、warpage_pv 未到达；热/力迭代、请求/实际 PC、KSP reason、final_residual/true_residual 未到达。首因见本轮 stdout.log 及偏离清单；没有回填缺记录。

### P1/assembly-2

CTest exit=未运行；状态=NotRun。

run_record、verdict、notes、needs_attention 未生成/未到达，不能作为 pass。C1–C10、A1–A3、W1/W2/W4 均未验证；np1_r1、np1_r2、np2_r1 的 digest、网格 SHA、分区、T_max、warpage_pv 未到达；热/力迭代、请求/实际 PC、KSP reason、final_residual/true_residual 未到达。首因见本轮 stdout.log 及偏离清单；没有回填缺记录。

### P1/assembly-3

CTest exit=未运行；状态=NotRun。

run_record、verdict、notes、needs_attention 未生成/未到达，不能作为 pass。C1–C10、A1–A3、W1/W2/W4 均未验证；np1_r1、np1_r2、np2_r1 的 digest、网格 SHA、分区、T_max、warpage_pv 未到达；热/力迭代、请求/实际 PC、KSP reason、final_residual/true_residual 未到达。首因见本轮 stdout.log 及偏离清单；没有回填缺记录。

### M/assembly-1

CTest exit=未运行；状态=NotRun。

run_record、verdict、notes、needs_attention 未生成/未到达，不能作为 pass。C1–C10、A1–A3、W1/W2/W4 均未验证；np1_r1、np1_r2、np2_r1 的 digest、网格 SHA、分区、T_max、warpage_pv 未到达；热/力迭代、请求/实际 PC、KSP reason、final_residual/true_residual 未到达。首因见本轮 stdout.log 及偏离清单；没有回填缺记录。

### M/assembly-2

CTest exit=未运行；状态=NotRun。

run_record、verdict、notes、needs_attention 未生成/未到达，不能作为 pass。C1–C10、A1–A3、W1/W2/W4 均未验证；np1_r1、np1_r2、np2_r1 的 digest、网格 SHA、分区、T_max、warpage_pv 未到达；热/力迭代、请求/实际 PC、KSP reason、final_residual/true_residual 未到达。首因见本轮 stdout.log 及偏离清单；没有回填缺记录。

### M/assembly-3

CTest exit=未运行；状态=NotRun。

run_record、verdict、notes、needs_attention 未生成/未到达，不能作为 pass。C1–C10、A1–A3、W1/W2/W4 均未验证；np1_r1、np1_r2、np2_r1 的 digest、网格 SHA、分区、T_max、warpage_pv 未到达；热/力迭代、请求/实际 PC、KSP reason、final_residual/true_residual 未到达。首因见本轮 stdout.log 及偏离清单；没有回填缺记录。

## 资源、现场、索引和偏离

| 操作 | UTC | MemAvailable GiB | load1 | 暂缓采样数 |
|---|---|---|---|---|
| A/configure-attempt1 | 2026-12-17T04:01:45Z | 7.809 | 3.53 | 0 |
| A/configure | 2026-12-17T04:02:41Z | 7.214 | 4.6 | 0 |
| A/build | 2026-12-17T04:06:23Z | 7.834 | 5.98 | 6 |
| A/build-support | 2026-12-17T04:14:51Z | 7.101 | 5.58 | 11 |
| A/vv | 2026-12-17T04:23:36Z | 5.714 | 5.87 | 14 |
| A/unit | 2026-12-17T04:53:33Z | 7.361 | 5.84 | 2 |
| A/assembly-1 | 2026-12-17T04:54:24Z | 7.519 | 4.77 | 0 |
| A/assembly-2 | 2026-12-17T04:54:25Z | 7.549 | 4.77 | 0 |
| A/assembly-3 | 2026-12-17T04:54:25Z | 7.545 | 4.77 | 0 |
| A/m3 | 2026-12-17T04:54:26Z | 7.542 | 4.63 | 0 |
| P1/configure | 2026-12-17T04:06:22Z | 7.910 | 5.98 | 5 |
| P1/build | 2026-12-17T04:14:50Z | 7.106 | 5.58 | 14 |
| M/configure | 2026-12-17T04:06:18Z | 7.991 | 5.89 | 0 |
| M/build | 2026-12-17T04:23:58Z | 5.427 | 5.72 | 5 |

源码现场：

- A before：HEAD=`3785413d42c53e312fdd984d6f38952a2bf049f2`；porcelain=空（干净）；原文 `A/source-before-{head,status}/stdout.log`。
- A after：HEAD=`3785413d42c53e312fdd984d6f38952a2bf049f2`；porcelain=空（干净）；原文 `A/source-after-{head,status}/stdout.log`。
- P1 before：HEAD=`4e048294db17e0de48293ada7cc6fb550c805ff6`；porcelain=空（干净）；原文 `P1/source-before-{head,status}/stdout.log`。
- P1 after：HEAD=`4e048294db17e0de48293ada7cc6fb550c805ff6`；porcelain=空（干净）；原文 `P1/source-after-{head,status}/stdout.log`。
- M before：HEAD=`08d5f80525ba4a7169e9c56f2fa49721de869498`；porcelain=空（干净）；原文 `M/source-before-{head,status}/stdout.log`。
- M after：HEAD=`08d5f80525ba4a7169e9c56f2fa49721de869498`；porcelain=空（干净）；原文 `M/source-after-{head,status}/stdout.log`。

索引：identity/ 为身份、完整提交差与 diff；static/ 为 A/P1/M 原源码只读快照及哈希；各端 configure/build/ 为完整命令、输出与退出码；各轮 ctest-temporary/ 保留 CTest 原始现场；archives/<轮次>/ 下是 cleanup 入口复制的临时树及 SHA256.json；collector-selfcheck/ 为自检；analysis.json 为只读复核；SHA256SUMS.json 是证据全量文件索引（不包含该索引自身和构建中间产物）。全部原始日志留在仓库外。

### 停止原因、首错与计划偏离

用户最后的越界停止规则在本轮适用：A 标签轮出现独立的范围外事件断言失败。发现并核实后未修补测试或产品代码，未启动 P1 或 M 的验收执行；已启动的 A 命令自然完成，未中断任何共享队列或实际构建/测试。原始失败轮次全部保留，没有重试覆盖。

| 项目 | 首错/原因与定位 | 归属及处置 |
|---|---|---|
| A field_compare_fem_fvm：Failed | `tests/integration/field_compare/fixtures.py:244` 断言 `3-2-1 constrained_dofs=6 (3+2+1)` 在日志中；FVM 输出只有 FVM_ENERGY/FVM_LINEAR/FVM_ELASTIC 等，未含该条。`A/vv/stdout.log:52` 起，断言为 :61–63；原事件载荷保留在失败输出中。该字串在 FEM 的 `apps/chipcae-solve/src/pipeline.cpp:932` 发出，FVM 路径不发出同一字串。 | INT 夹具与 M3 日志边界；仅确认缺少断言要求的事件，不能推断物理约束缺失或数值错误。修夹具或产品事件均不在可改列表，交架构师裁定。是本次停止原因。 |
| A field_compare_unit：Failed | `tools/vv/field_compare.py:388`：`real output destination is inside a git tree`，`A/vv/stdout.log:116–128`。TMPDIR 虽在报告工作树外，但 `/workspace/.git` 存在，保护函数按所有父目录 `.git` 存在性拒绝。 | INFRA 路径选择；INT 保护逻辑原样生效。输出仅来自单元测试生成的合成负载及 real 分类开关，未使用真实板数据。可另行调整仓库外 TMPDIR；本轮因独立范围外阻塞停止，没有改环境后重跑。 |
| A real_case_crosscheck_cli：Failed | 两个单元用例期望 exit=0，实际 exit=2，同样报 `real output destination is inside a git tree`；`A/vv/stdout.log:209–227`。crosscheck 在 `tools/vv/real_case_crosscheck.py:228` 调用同一 ensure_output_allowed。 | INFRA / INT；与上一行同一父目录标记原因，不当作 P1 引入。 |
| A assembly：Failed（标签及三次专跑） | `notes=["usage error: invalid or duplicate material id"]`；record exit=2，CTest exit=8。`A/vv/stdout.log:133–177`；专跑见 `A/assembly-{1,2,3}/stdout.log`。原库已有 copper，A 仍追加 copper；清理前实际 ID 列表含两份 copper。 | INT / A 既有夹具；是本卡预先预期的基线阻塞。P1 静态去重变更已确认，P1 未实跑，不能据此声称转绿。没有触及求解器，不能归 M3-LS。 |
| A vvccx_regen_l1：Skipped | 实际依赖诊断 `SKIP: ccx executable unavailable: ccx`，四个子用例跳过并使整个 CTest exit=77；`A/vv/ctest-temporary/LastTest.log` 的 vvccx_regen_l1 段。用例中的 missing numpy/scipy/version mismatch 行是该单元测试的依赖矩阵模拟，不替代实际 ccx 缺失首因。 | INFRA；不计通过。 |
| A field_compare_outline_bbox：Skipped | 原文 `SKIP: BLOCKED-BY #205 (column_gmg rejects outline without cut cells)`；同一 LastTest.log 对应段。 | M3 / column_gmg 功能条件；不放宽门、不改 SKIP。 |

没有 P1 运行结果，无法判定新增 Failed、转绿或 #483 因果。表中的 Passed→NotRun 只是验收证据缺失造成的形式不满足，不是观察到 P1 性能退化。所有 P1 计划项（vv、unit、三次 assembly、M3）和 M 三次 assembly 均为未运行，不算通过；未产生 CTest 退出码或数值记录。独立 M 的配置、构建和恰一项 assembly 注册均已完成，但不补齐 A/P1 缺证。

其它偏离和缺口：

- A 首次 configure exit=1：未提供无关 PieceUnion 注册所需参考档，原文位于 `A/configure-attempt1/stderr.log`。随后三端同用既有合成参考 JSON `/workspace/tasks/diag-fvm-base-dm/baselines.json`，声明 base=`881b6188493896b1583553aa7e378a540257c8b3`。该档仅满足未运行的 PieceUnion 配置条件，不调用旧求解器，不把其输出计入本卡证据；没有伪造基线或改注册。该配置恢复不是求解调参。
- 配置、注册发现按只读准备工作分组完成，首次 -N 在构建前运行，原文包含当时缺二进制提示；构建后另存 postbuild 输出，没有覆盖原文。原命令的关键顺序仍先 A 实跑；P1/M 实跑因停止规则未启动。M 额外读取过一次包含六个名字的 JSON 注册元数据（`M/test-metadata/`），仅只读发现，未执行其它 M 测试；与计划只列 assembly 的更窄发现范围不符，明确记录本偏离。
- 三端 shim 默认自动设置共享 ccache，CMakeCache 中 launcher=ccache；新建且未复用的是 CMake build 目录。全局编译器缓存未禁用，不能将本证据表述为严格禁止所有形式缓存的构建；没有复用其它工作树的验收二进制或输出。因停止规则不清缓存重建，也不以编译时间推断 P1 效果。
- A build 及较早 configure 仅有 250 ms /proc RSS 采样峰值，可能漏瞬时峰值；之后启用 GNU time（逐轮 time.txt）与同一实际子进程 4096 MiB 监控并行保存。没有观测到超过上限的进程，但不能将缺少精确峰值的早期操作声称为完整峰值证明。
- A 装配全部在校验前中止，没有内部辅助求解；未生成 case/profile、组合装配 stack、manifest、events 或 np 输出。C1–C9、A1–A3、W1/W2/W4 未到达；C10=True 只证明失败诊断 result 的分类合同，不代表装配通过。C7/C8 独立核对的 False 意为缺重复/np2，不能解释为摘要或数值不一致。
- 仓库外采集器初版和加入口筛选后的当前版本均自检正常及异常清理；当前版本证据为 `collector-selfcheck-v2/PASS`。观察只归档实际 assembly 入口，排除 unit 中模拟 run_record；实际四个源临时目录均在原清理后消失。每份档案均有原始逐文件 SHA256。
- `pkg-config --modversion expat` 三端 exit=1（缺 pc 元数据），不能伪称该命令成功；CMake 实际采用 pinned Expat R_2_10_0 源构建，configure/编译日志及依赖源码可定位。它没有阻止 Release 构建。Kokkos 可选材料库未启用；brief 指定的五项开关全部为 ON。
- 无新增 C/C++ 文件或改动，clang-format 23.1.5 的 `-i` / `--dry-run --Werror` 无适用对象；只确认固定格式化器版本。related-tests 选择器若为空不传入 `ctest -R`；本轮只执行 brief 指定标签和测试名，没有全量 CTest。


## A→P1 完整 diff（读码证据）

以下展示全部差异；为文档空白检查移除了空白上下文行的单个空格前缀。可应用的逐字原始 diff 完整保存在 `identity/check-6/stdout.log`，由 SHA256SUMS.json 索引，未改原档。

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

## 观察、证据缺口与待裁定

观察：前次 A/P1/M_prior 身份、祖先及 #483 的 3 文件 +144/−1 差异已核实；三端有效关键配置一致，Release 必需目标已构建；A 标签轮实测 32 Passed、4 Failed、2 Skipped，unit 专跑通过、M3 四项 Passed（exit=0，462.411s），三次 assembly 均在重复 copper 校验处失败。装配标签轮及三次专跑均完整留档，所有失败与 null 原值保留。

证据缺口：范围外事件断言触发用户的停止规则，P1 的 vv/unit/assembly/M3 与 M_prior 三次 assembly 没有执行；本次 M_resume 仅固定身份，未构建、未检查注册、未运行三次 assembly；不能作 A/P1 因果判断或声明当前主线回归通过。A 的最终 M3 结果见其单独命令和表；早期 RSS 只有采样峰值、共享 ccache、全局 .git 标记造成的 TMPDIR 保护失败等限制均已披露。真实板、Mac 未验证。

待裁定：INT/M3 夹具—事件合同的范围外失败归属与修复；INFRA 临时路径与依赖缺失的处置；旧简报第 10 条冲突及 #497 HOLD 的首席与 vv 书面裁定。HOLD 保持；文档提交不表示 HRV 通过，不写回 #497，不触发 N3/RB-1，不重启 FVM 力学交叉验证。
