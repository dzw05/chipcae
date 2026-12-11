# 真实板端到端 HOLD 解除：前置核对证据

## 结论与证据口径

HOLD 保持，原因：前置未满足；P1/P2 未在本次查询的 origin 分支头中出现，fetched main 仍保留两处阻塞。

本次核对时间：2026-12-11 14:25:15–14:25:58 UTC（22:25:15–22:25:58 UTC+8）。这不是验收失败，也不是验收通过。未构建、未运行测试，未观察运行时不收敛。

- **实测（Git 查询）**：本次 fetch、远端分支清单、完整 SHA、父提交及命令退出码。
- **读码结论**：基线中的 jacobi 默认值、顶层 box 断言和 vv 标签注册；不替代运行证据。
- **引用，未复测**：下文历史 jacobi 迭代数。

真实板未验证。Mac 未验证。

## 基线、前置提交与父提交

开工工作树干净，分支为 `vv/vv-int-real-case-hold-release-verify`。`git fetch origin` 退出 0，无输出。开工 HEAD 与 fetched `origin/main` 相同；本次提交只添加本 README。

| 对象 | 完整 SHA | 父提交 / 状态 |
| --- | --- | --- |
| 基线 M / 开工 HEAD / fetched origin/main | `f87a2999fd764dda5e95f33c0a19b3b1dbed6f69` | `f82bb37fa1ec290a416db1de6e2f48c0ade35f33` |
| P1 本地 `vv/ls-realcase-e2e-amg-default` | `48e78f7908770ca732a2a864f323fc337a99c35e` | `520c9b5b23c6dd642634f0fde40a17d0d2b40831`；仅测试提交，不是合入证据 |
| P1 远端实现 / 合入提交 | 未取得 | 远端无匹配 head；main 仍强写 jacobi |
| P2 远端实现 / 合入提交 | 未取得 | 远端无 footprint-box 匹配 head；main 仍断言顶层 box |
| expected-materials 远端 HOLD head | `2bf7c38d6aefecdc14c5d267a48f7590db10288e` | `c3453dee18c8e682b3639a5506874170f041be93` |
| dup-material 远端 HOLD head | `fcef228d8e06cd1b6341b7a77b93e7bf4dfb0b32` | `f1a66ae360809a2d8049e778db20c872e65e9e7e` |
| 确认树 H / merge parents | 未创建 | 前置未满足，无确认合并或 ancestry 验收 |

P3（两条 HOLD 分支仍可用）已由远端查询确认。P1、P2 不满足“已合入，或已推送且 ci-ok 绿”。未取得可用于放行的 P1/P2 远端实现 SHA，因此没有 ci-ok 绿的证据，也不声称 CI 为红。

本地 P1 的 `git merge-base --is-ancestor ... origin/main` 退出 1；`git show --stat` 仅列 `test_real_case_unit.py`（213 additions / 5 deletions）。本分支开工时 `git diff --name-only origin/main...HEAD` 无输出，未发现本卡所谓“上一提交新增 failing acceptance tests”；不导入其它分支的测试来代替前置实现。

## 完整命令与原始证据

命令均在 `/workspace/chipcae-vv-int-real-case-hold-release-verify` 执行。下表列出本次前置 Git/读码核对的全部命令；各日志保存命令、退出码、完整 stdout/stderr。JSON 同时保留 UTC 时间与 argv。

文档与提交核对日志：`/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/verification.json`。

机器可读原文：`/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/commands.json`。

| 日志（绝对路径） | 完整命令 | 退出码 |
| --- | --- | --- |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/00.log` | `git fetch origin` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/01.log` | `git status --porcelain=v1` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/02.log` | `git rev-parse --show-toplevel --abbrev-ref HEAD` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/03.log` | `git rev-parse HEAD origin/main` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/04.log` | `git log -5 '--format=%H %P %s'` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/05.log` | `git ls-remote --heads origin` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/06.log` | `git for-each-ref '--format=%(objectname) %(refname)' refs/heads refs/remotes/origin` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/07.log` | `git log origin/main -30 '--format=%H %s'` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/08.log` | `git ls-remote --heads origin main '*realcase*amg*' '*real-case*amg*' '*footprint-box*' vv/v-int-real-case-expected-materials-regions vv/v-int-real-case-assembly-dup-material` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/09.log` | `git show -s --format=%H%n%P%n%s origin/main origin/vv/v-int-real-case-expected-materials-regions origin/vv/v-int-real-case-assembly-dup-material` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/10.log` | `git show-ref --verify refs/heads/vv/ls-realcase-e2e-amg-default` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/11.log` | `git show-ref --verify refs/heads/vv/vv-int-real-case-assembly-footprint-box` | 128 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/12.log` | `git merge-base --is-ancestor refs/heads/vv/ls-realcase-e2e-amg-default origin/main` | 1 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/13.log` | `git show --stat --oneline refs/heads/vv/ls-realcase-e2e-amg-default` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/14.log` | `bash -o pipefail -c 'git show origin/main:tools/vv/real_case_e2e.py \| rg -n '"'"'preconditioner.*jacobi'"'"''` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/15.log` | `bash -o pipefail -c 'git show origin/main:tests/integration/real_case_e2e/test_real_case_assembly.py \| rg -n '"'"'"box" in part'"'"''` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/16.log` | `git diff --name-only origin/main...HEAD` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/17.log` | `git ls-tree -r --name-only HEAD tests/integration/real_case_e2e/hold_release_evidence` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/18.log` | `git show origin/main:tests/integration/real_case_e2e/CMakeLists.txt` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/19.log` | `git show -s --format=%H%n%P%n%s refs/heads/vv/ls-realcase-e2e-amg-default` | 0 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/20.log` | `git cat-file -e origin/main:tests/integration/real_case_e2e/amg_default_evidence/README.md` | 128 |
| `/workspace/tasks/logs/vv-int-real-case-hold-release-verify-20261211T142515Z/21.log` | `git cat-file -e refs/heads/vv/ls-realcase-e2e-amg-default:tests/integration/real_case_e2e/amg_default_evidence/README.md` | 128 |

远端全量 `git ls-remote --heads origin` 退出 0，原文保存在 05.log；其中无 P1/P2 匹配分支。针对性查询的原始输出如下（退出 0）：

```text
f87a2999fd764dda5e95f33c0a19b3b1dbed6f69	refs/heads/main
fcef228d8e06cd1b6341b7a77b93e7bf4dfb0b32	refs/heads/vv/v-int-real-case-assembly-dup-material
2bf7c38d6aefecdc14c5d267a48f7590db10288e	refs/heads/vv/v-int-real-case-expected-materials-regions
```

基线驱动查询原始输出（退出 0，读码结论）：

```text
650:    linear = params.get("linear", {"preconditioner": "jacobi", "rtol": 1e-12})
652:    _require(linear.get("preconditioner", "jacobi") in ("jacobi", "gamg"),
653:             "FVM preconditioner must be jacobi or gamg")
758:                solver=dict(linear=copy.deepcopy(params.get("linear", {"preconditioner": "jacobi", "rtol": 1e-12}))),
1139:    record["solver"] = [dict(name=p["solver"], preconditioner=linear.get("preconditioner", "jacobi"),
```

基线 assembly 查询原始输出（退出 0，读码结论）：

```text
54:    assert all("box" in part and "polygon" not in part for part in parts), parts
```

退出 128 的 P2 本地 ref 查询只表示该精确本地 ref 不存在；远端是否存在由成功的全量远端查询判断。两个 `cat-file -e` 退出 128 表示 P1 evidence README 在基线与本地 P1 中均不存在。上述非零码均为前置查询结果，不是测试失败。

## 验收输出摘要与未测项

依 brief“任一不满足，停下……前置未满足，不算失败也不算通过”，在构建之前停止。没有重试、调参或确认树手工补丁。

| 验收项 | 本次结果 / 证据边界 |
| --- | --- |
| Release configure/build、full-ctest-env、clean M/H worktrees | NOT RUN；未创建构建或确认树 |
| free/load、编译器与依赖配置、cache、MPI/Python/fixture 可用性 | 未测；不能声称环境满足 |
| 两个 realcase 测试注册 | NOT RUN；无 CTest 原始注册输出，不以读码代替 |
| realcase_real_case_unit、实际 unittest 数与无 skip | NOT RUN；计数未测 |
| realcase_real_case_assembly 三次独立 TMPDIR | NOT RUN；0 次执行，不是 0 次失败 |
| verdict、C1–C10、A1–A3、适用 W 检查 | 未测；没有 True 或 pass 的实测结论 |
| np1_r1/r2 digest、np2_r1、C8 的 1e-8 比较 | 未测；没有删减检查或去掉 np2 |
| lid/stiffener、footprint box、材料、cut cells、welded interfaces、零位移 | 未测；断言原样保留 |
| M3 四项注册与执行 | NOT RUN；无 Passed/Skipped/Failed 计数 |
| 外部 observer、record/stack/case/solver log 归档 | 未启动；没有运行产物，不能证明指标 |
| 墙钟 / 单进程最大 RSS / FVM_LINEAR 与 fallback | 未测；不以 0 填充 |
| stack SHA256、layer/region 数、_expected_materials、HDF5 materials | 未测；不回填历史或计划值 |
| git diff M...H --stat / full diff / gate-line filter | 未执行；H 不存在，不能声称确认树门比较通过 |
| vv 注册、基线状态映射 A、确认状态映射 B | NOT RUN；无映射，无已知 baseline skip/failure 实测清单 |

M3 待验收名称：`solve_fvm_default_amg`、`solve_fvm_thermal`、`solve_fvm_elastic`、`fvm_fvm_case_e2e`；既有迭代限额未变更，未作为 assembly 新门。

六个历史材料口径均未在本次复测：region-only → copper；regions+parts 去重 → copper/silicon/underfill；board+part → fr4_eq/copper；layer+regions 保留 fr4_eq；excluded bodies 不贡献材料；duplicate parts → copper/silicon。

## AMG / jacobi 对照

| 证据类型 | 预条件子 | 热场 / 力场迭代数 | 最终残差、np、重复次数 |
| --- | --- | --- | --- |
| 确认树实测 | 未测 | 未测 / 未测 | 未测 |
| 引用，未复测 | jacobi | 783 / 1044 | 本次未取得原始运行日志，不补填 |

jacobi 数字引用 `/workspace/briefs/vv-int-real-case-hold-release-verify.md` 的“比较口径”第 4 条（该 brief 指向历史 M3 证据）。本次查询的 main 和本地 P1 都没有 `tests/integration/real_case_e2e/amg_default_evidence/README.md`，故不能引用 P1 的运行结果。不能据此认定 AMG 已收敛、存在 hypre 或触发 GAMG fallback。

## 门对照

下列为 brief 要求的验收口径；本卡未修改任何代码、测试、期望或门值。因未形成 H，表中均不是 M/H 静态比较或运行通过证据。

| 门 / 期望 | brief 要求值或语义 | 本次状态 |
| --- | --- | --- |
| linear rtol | 1e-12 | 本卡未改；驱动基线读码见上；H 未核对 |
| max_iter | 不写，求解器默认 500 | 本卡未改；H 未核对 |
| 热场/力场 residual guard | 保留原语义，按当前行号核查 | 本卡未改；H 未核对 |
| PARALLEL_RTOL / C8 | 1e-8，保留 np2 | 本卡未改；H 未核对 |
| 重复一致性 / C7 | np1_r1/r2 digest 完全相等 | 本卡未改；H 未核对 |
| A2 材料方向 | `set(expected) <= present`，并要求 copper/fr4_eq 均在 present | 本卡未改；H 未核对 |
| energy_imbalance | 1e-9 | 本卡未改；H 未核对 |
| synthetic_noncut_warpage_rtol | .05 | 本卡未改；H 未核对 |
| TIMEOUT、SKIP、xfail、assembly 断言、区域计数 | 保留现有口径，SKIP 不算通过 | 本卡未改；H 未核对 |

## 计划偏差与解除顺序

步骤 1 的前置检查触发停止，步骤 3–8 的确认合并、构建与全部测试延后；步骤 9 只产出此份“前置未满足”证据，不作解除声明。没有修改或删除验收断言，没有新增函数、CLI、脚本、测试或注册。

brief 同时要求 `-L vv` 全标签回归，又禁止执行 `realcase_real_case_thermal` / `warpage`。基线 `CMakeLists.txt` 的 vv 标签及 thermal/warpage 设置已留存 18.log；冲突仍待范围裁定。本次所有 CTest 均未执行，未静默过滤标签。

驱动默认修复位于 `tools/vv/real_case_e2e.py`（P1），footprint 断言修复位于 `tests/integration/real_case_e2e/test_real_case_assembly.py`（P2），均不在本卡唯一可改文件内，故停止迭代并在外部任务总结中逐项标记 BLOCKED-OUT-OF-SCOPE。未实测失败，四类运行失败归因不适用。

后续在前置与全部验收满足后，由首席执行：P1/P2 合入 → expected-materials 的 `relaunch.sh --dry-run` 与 `RESUME=verify` → 合入 → dup-material 的 `RESUME=verify` → 合入 → via-annulus 的 `RESUME=verify`。本卡未执行 relaunch/card-launch、push 或对外联系。未触及 C/C++ 文件，clang-format -i / --dry-run --Werror 不适用。

HOLD 保持，原因：P1/P2 前置未满足，解除验收尚未运行。真实板未验证。Mac 未验证。
