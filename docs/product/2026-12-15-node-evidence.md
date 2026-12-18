# 2026-12-15 九组逾期节点证据核对

## 核对基线与口径

本页是证据索引，不新增接口、格式、门值或到期裁定。时间均为 2026 年、UTC+8。
开工核对始于 12-15 20:32；PR 状态快照与复查时间见 PR 索引，归档查询时间见 E5。
工作树起点为 `c2b815f81b8d8ff4c5758e3f1e87347f5a3abcbf`，本地 `origin/main`
与 `gh api repos/dzw05/chipcae/commits/main` 返回的远端 main 均为
`4cb2398165ce3d88dd9c8ed3f941255332c5b090`。以下源码静态证据按该 main 核对；
涉及的求解、IO 和桌面文件与工作树起点相同。本轮仅在 Linux box 读取材料，未实跑节点、Mac 或真实案例。

规划阶段 20:29–20:30 的 `gh` 网络失败，本轮重试成功，远端状态以本轮 `gh` 只读结果为准，
没有将旧连接器快照当成新查询。计划偏差：#499 在规划后已合入，故不再将历史评审阻塞写成当前阻塞。
合入只改变前置状态，不改变节点通过数。沿用产品历史计数：达成 6／未达成 9／待验证 6；
本页九组是跟踪分组，不是九个新增验收项。

证据类型分为：当前远端状态、当前源码静态核对、本地裁定／计划、历史实测转述、推断、未实跑。
本地材料只作脱敏概述；相对文件名供获授权的内部复核者定位，不表示这些材料已公开入库。
原始查询、完整本地位置、命令退出码和核对记录保留在本卡日志，不复制私有交接正文或真实板内容。

| 引用 | 来源日期、相对文件名或源码符号 | 类型与适用范围 |
|---|---|---|
| E1 | `plan/2026-12-15.pm-priority.md`（07:10）；`plan/2026-12-15.md`（20:20、20:29、20:31） | 本地计划；九组、演示、排序与恢复范围。早间 PR 状态已由下表替代 |
| E2 | `plan/2026-12-10.md`「逾期重定（首席 12-10 07:30）」；`plan/2026-12-11.md`节点行 | 本地期限裁定与后续快照；矩阵“原截止”指本轮开工前已裁定期限，并非最早的 11/21 目标日 |
| E3 | `handoff/rulings/pr497.md`（12-14 21:18、12-15 07:25、08:25）；`vv-int-real-case-hold-release-verify-last.md`末尾撤回记录 | 本地裁定／历史证据；N3 与 HRV，旧首段解除结论已撤回 |
| E4 | `handoff/rulings/solver-escalations-1212.md`（12-13 21:10、12-15 08:12）；`solve-n14-fem-mac-accept-gap-last.md`（续跑 afb7b71b 记录）；`line-items.log`（12-15 20:25） | 本地裁定／历史实测转述；N14、w3w5。FEM 历史候选头 `afb7b71b3189f622bc212db78bf559daf566ec80`；本轮 verify 工作树头 `146ef9b170ebd0094615c2a66f41fa8634b8be00`，尚无完成结果，不能混作 main 验收 |
| E5 | `vv-mac-highmem-node-accept-last.md`；12-15 20:51:21 的 `gh run list --workflow mac-highmem.yml --limit 3`；[运行 49235043106](https://github.com/dzw05/chipcae/actions/runs/49235043106) | 当前远端归档状态／历史实测转述；最新返回项为 12-14 completed/failure，绑定头 `2985071ace6abbc96e6e05acb642d40bf5ec0971`；工具实现头 `22f1274a40ca61c859fd54104959d5d8b922465b` 的 box 自测不等于 Mac 节点通过 |
| E6 | `docs-drafts/f1130-acceptance.md`（12-03 改单、12-14 07:15 复核）；`handoff/rulings/f1130-2026-12-03-2030.md` | 本地验收材料／裁定；F-1130 按新单未达成，原单旧计数不能沿用作新单通过 |
| E7 | `handoff/rulings/pr494.md`（12-14 21:18、12-15 08:25）；`vv-int-rb1-mac-real-board-first-run-last.md`；E1 的 12-14 13:04 Mac 收尾记录 | 历史实测转述／本地裁定；分别是 box 准备失败和 Mac S09 失败，不能拼接为一次通过运行；早间产品快照 main 为 `2985071ace6abbc96e6e05acb642d40bf5ec0971`，Mac 运行实际确认树完整头未在本轮核实 |
| E8 | `handoff/rulings/pr439.md`（12-08、12-09）；`handoff/status/mesh.md`（12-12 08:10）；`mesh-444-occt-gate-rerun.md` | 本地裁定／现行卡；N21 的 HOLD、OCCT 重跑条件 |
| E9 | `handoff/rulings/pr499.md`（12-15 20:24）；`line-items.log`（20:18、20:24、20:29）；PR 索引 | 本地历史门记录与当前远端状态；clip-edge → prism |
| E10 | `docs-drafts/node-1121-acceptance.md` 的 K-A/K-C/K-D 对照；E1 | 本地验收材料；N17/N16/N19 分别的证据边界，不代表这些历史卡仍可派发 |
| S1 | `solvers/fvm/elastic/src/elastic.cpp`：`ritz_space`、`CoarseCorrection`、`rigid_basis`、`MatNullSpaceRemove` | 当前源码静态核对；#495 的粗空间与零空间处理，不能代替 N14 当前验收 |
| S2 | `io/src/vtkhdf_results_reader.cpp`：`ResultsReader::read_cut(const std::vector<std::string>& fields)` | 当前源码静态核对；#496 的场子集读回，不能证明 FVM 桌面验证 |
| S3 | `apps/chipcae-solve/src/case_loader.cpp` 的 `linear.rtol`／`linear.max_iter` 读取；`product_pipeline.hpp` 的 `product::problem`；`solvers/fem/src/product_thermoelastic.cpp` 的 `KSPSetTolerances` | 当前源码静态核对；#501 参数接线，不代表 N14 或真实全链通过 |
| S4 | `io/src/io_stats_export.cpp`：`reduce_io_stats`、`format_io_stats_json`、`write_io_stats_json`；`io/src/vtkhdf_results.cpp`：`ResultsWriter::finalize`；`apps/chipcae-solve/src/pipeline.cpp`、`fvm_pipeline.cpp` 三处 `writer.finalize()` 后调用 | 当前源码静态核对；耦合说明与 N20 统计边界 |
| S5 | `desktop/src/MainWindow.cpp`：`openResultsPath`、`captureResults`；`desktop/viewer/ResultControls.cpp`；`ResultView.cpp`：`capture`；`desktop/io/ResultSession.cpp`；`desktop/provenance/Provenance.cpp`：`writeCapturedPng` | 当前源码静态核对；四入口恢复说明、PNG 缺口，GUI 未实跑 |

S1–S5 的提交基线统一为上列完整 main SHA。本地计划与日志不是 Git 提交，提交号不适用；
其来源日期与本轮读取时间分列，缺少绑定头的运行结论不提升为当前 main 实测。
E1–E10 的本地材料读取时间统一记为 12-15 20:32–20:51 的核对窗口；未保存逐文件秒级读取时间，
不补造精确时刻。S1–S5 的源码读取／比对在同一窗口内完成，PR 与远端归档使用各自单列的查询时刻。

## PR 状态索引

下表集中登记 PR，其他条目引用编号，不另建重复状态行。查询命令为
`gh pr view <编号> --repo dzw05/chipcae --json number,state,headRefOid,mergedAt,mergeCommit,reviewDecision,url,labels,body`。
初次完整查询窗口为 12-15 20:44:54–20:45:02；`reviewDecision` 返回空字符串，不能据此推定评审批准。
12-15 20:49:31–20:49:34 再查 #497/#498/#499/#500/#502/#444/#439 与远端 main，状态和完整头号均未变化。
提交前于 12-15 20:54:58–20:55:01 再次只读复查上述七项与远端 main，结果仍相同。
HOLD 来自对应裁定，不能仅凭 labels 为空判定解除。

| PR | 完整 `headRefOid` | 当前状态／合并提交 | 证据与处理口径 |
|---|---|---|---|
| [#495](https://github.com/dzw05/chipcae/pull/495) | `4866010d67dbf6f1a1b4d9eb05a3621dc1ed5205` | MERGED；`a70dd6fdf1021d86828d85f33d2589d23cf7913a` | 12-15 07:47:13 合入；S1，仅为 N14 FVM 前置 |
| [#496](https://github.com/dzw05/chipcae/pull/496) | `540449d5933ce3b28b5c778c8ca4e691afbe1762` | MERGED；`3feb77766c259d8066040560ff9c14668262d697` | 12-15 07:26:47 合入；S2，读回能力不等于桌面验收 |
| [#501](https://github.com/dzw05/chipcae/pull/501) | `b25f7c34bd8faf53602f0f1f0a5967e2fa3363e0` | MERGED；`c2b815f81b8d8ff4c5758e3f1e87347f5a3abcbf` | 12-15 12:41:07 合入；S3，仅为产品参数前置 |
| [#497](https://github.com/dzw05/chipcae/pull/497) | `190f52f94ca51d528d5c66594e94e50e66081583` | OPEN；未合入 | E3：HOLD 保持；12-15 08:25 已更正旧 PR 描述，未形成解除证据 |
| [#498](https://github.com/dzw05/chipcae/pull/498) | `15a6c5e15c6b978cd0b392ebc840029a1e739fce` | OPEN；未合入 | W4 均匀温度子条件前置，继续正常评审；不能写未开 PR |
| [#499](https://github.com/dzw05/chipcae/pull/499) | `559a39a5833b0f53f3c180ac18d76dbfdb1e2fd0` | MERGED；`4cb2398165ce3d88dd9c8ed3f941255332c5b090` | 12-15 20:29:37 合入；E9：20:18 REVIEW-CAP／REVIEW_UNAVAILABLE 是历史阻塞；20:24 正常门恢复后自动合入，不是以工具不可用放行 |
| [#500](https://github.com/dzw05/chipcae/pull/500) | `4be9c5d7d94e7f167388df455a126b0795691b37` | OPEN；未合入 | Mac 临时路径迁移前置，继续正常评审；未代替 S09 重验 |
| [#502](https://github.com/dzw05/chipcae/pull/502) | `e6768f4c4f6ba2795ac701b606caa8683bf4a923` | OPEN；未合入 | delta-t 前置仍待正常评审，w3w5 继续等上游 |
| [#444](https://github.com/dzw05/chipcae/pull/444) | `44298428177dc9506ca28db3008c761980dfec36` | OPEN；未合入 | E8：HOLD 保持；仍须 OCCT 精度门合格，不能用其他 CI 绿替代 |
| [#439](https://github.com/dzw05/chipcae/pull/439) | `b4563a747d57e375c01d4867c23b9b4ebcb771c4` | OPEN；未合入 | E8：HOLD 保持；修复依赖与新 main 的 occt-step-gate／ci-ok 条件未获闭合证据 |
| [#421](https://github.com/dzw05/chipcae/pull/421) | `91be797f4b944778ea469692a8825e5075ed18c3` | MERGED；`bb4a6ba7789b98ee2f1f7a92913899df3be88644` | 12-07 合入的厚度序列前置；不等于三档运行通过 |
| [#435](https://github.com/dzw05/chipcae/pull/435) | `f00d7419d09a4e87aad233225f620370739c0645` | MERGED；`572f853d7d8f0b1f5fde96e8fc50e6314725885d` | 12-07 合入的三档报告器前置；不重复派发 |
| [#481](https://github.com/dzw05/chipcae/pull/481) | `6654fd0ea094eda98a8e2b6e3d7e307bf9c7565d` | MERGED；`3785413d42c53e312fdd984d6f38952a2bf049f2` | 12-12 Timoshenko 精度前置；不覆盖 C9 全部条件 |
| [#482](https://github.com/dzw05/chipcae/pull/482) | `ed36def3eaf5355ab659be1b6f75a5178b123ea5` | MERGED；`9d16562deee7c2f5d3c3f0ff5880847c7efb70e6` | 12-13 产品 pmg_colagg 前置；历史 Mac 粗层运行不等于真实全链 |
| [#491](https://github.com/dzw05/chipcae/pull/491) | `031c6044e308b5e01403584464061817e0f45a8b` | MERGED；`69126cddef76028d0d871a3eaf13804dd80cd2da` | 12-13 托管热力链增加精度项；仅 C12 部分证据 |
| [#494](https://github.com/dzw05/chipcae/pull/494) | `daf4656c6db98fd206e8dbe6ea3f1d13e397819c` | OPEN；未合入 | E7：box 准备失败证据文档，可按正常流程评审；不算 RB-1／Mac 验收 |

E9 的原始门记录依次为 20:18 `REVIEW-CAP rounds=3 cap=3`、
20:24 `verify-must rc=0 cb=VERDICT: APPROVE`、
`gate oai_must_none_clear=1 cb=VERDICT: APPROVE`、20:29 `EXIT MERGED`。
20:24 裁定本身仅准重开正常评审，后续有效门记录与远端合并状态才支持当前结论。
本页未改裁定、wait 文件、标签或合并流程。

## 九组矩阵

原截止均已过，来自 E2，E1 为当前未闭合状态来源。建议统一在 **12-16 09:00** 复核；
相关 PR 或证据变化时提前复核。此时间是核对建议，不改变任何原期限，也不使用本卡 12-16 12:00 替代产品期限。

| 节点／责任模块 | 原截止 | 当前状态／节点验收 | 具体卡／PR | 已合入前置 | 未满足条件 | 下一可执行动作 | 建议复核时间 | 证据 |
|---|---|---|---|---|---|---|---|---|
| N14 FVM／求解器 | 12-11 20:15 | 逾期未闭合；本轮未实跑 | `solve-fvm-elastic-coarse-rigid-deflation`（已交付）；后续有效验收卡未确认 | #495 | 缺绑定当前 main 的完整验收与合格 Mac 证据 | 只读核对现行求解验收归档与 Mac 记录；`solve-n14-fvm-n21-converge-accuracy` 已诊断结项，不重起旧卡 | 12-16 09:00 | E1、E2、E4、S1、PR 索引 |
| N14 FEM／求解器、vv | 12-11 20:15 | 逾期未闭合；历史 NO_RETRY／OUT_OF_SCOPE 保留；box verify 恢复不等于验收完成 | `solve-n14-fem-mac-accept-gap` | #501 为独立参数前置，不能替代本卡 | 逐位基线、资源门及广回归无新增失败的对照尚未闭合；缺 81×81 合格 Mac 验收 | 读取 20:25 verify 起线、20:26 加回计划后的结果，按 08:12 裁定核对父提交对照；不重复 impl、不触发 Mac | 12-16 09:00 | E1、E2、E4、S3 |
| N2/N7/N11/N4／首席、vv | 12-11 12:00 | 逾期未闭合；历史 Mac highmem 红 | `vv-mac-highmem-node-accept`（归档判定工具，已交付） | 已有归档工具不构成节点前置验收完成 | 缺覆盖相应节点、绑定提交与完整日志的合格 Mac highmem 证据；工具自身 box 测试不能替代 | 只读核查最新归档与各必需测试状态，区分失败、未运行、跳过；不重复派已交付工具卡 | 12-16 09:00 | E1、E2、E5 |
| N21／首席、mesh、INFRA | 12-11 20:15 | 逾期未闭合；两 PR 仍 OPEN／HOLD | `mesh-444-occt-gate-rerun`；#444 → `ci-occt-libpath` #439 | 已有取整链前置；#499 合入不等于 OCCT 通过 | #444 精度门与 #439 的依赖修复、occt-step-gate／ci-ok 新证据未闭合 | 先核对 #444 重跑归档及全部依赖，后由有权限流程按既有裁定处理 #439；不自行撤 HOLD；精度 1e-10 不降 | 12-16 09:00 | E1、E2、E8、PR 索引 |
| N8／网格、求解器 | 12-11 20:15 | 逾期未闭合；三档未获合格证据 | 厚度三档／RB-2；当前新增运行卡未确认 | #421、#435，仅历史前置 | 缺官方力学路径的厚度三档 CLI 收敛、侧车、kz16 Mac 及逐档资源证据 | 只读检查现有三档归档；缺项按 RB-2 专项交责任模块确认合法运行卡，不重发已合入卡 | 12-16 09:00 | E1、E2、E6、PR 索引 |
| N3／vv、导入 | 12-12 12:00 | 逾期未闭合；HOLD 保持 | #497；`i-ipc-via-annulus-rings`（HOLD，仅关联） | 无可据以解除 HOLD 的新前置证据 | 缺满足 A/H 只差 P1 的比较证据，或首席／Zhiwei 的有效比较范围裁定 | 只读核对当前结论及范围裁定；向责任人列明缺项，不派发 HOLD 卡、不沿用撤回结论 | 12-16 09:00 | E1、E2、E3、PR 索引 |
| N10/N18/N20／vv | 12-12 12:00 | 逾期未闭合；RB-1 停在历史 S09 | `vv-int-rb1-mac-real-board-first-run`；关联 #494/#498/#500 | #501；统计写出能力 S4 | 详见 RB-1：S09 合格后的真实全链、授权与首故障范围均未闭合；统计文件存在不能判过 N20 | 先核查 RB-1 前置评审和范围裁定，再由获授权执行者准备验证；本卡只列证据、不执行 | 12-16 09:00 | E1、E2、E7、S3、S4 |
| N9／求解器 | 12-12 20:15 | 逾期未闭合；仍依赖 N8 | 当前有效卡／PR：未确认 | 无能替代 N8 验收的新增前置 | N8 未闭合，缺 N9 自身有效验收记录 | 先核对 N8/RB-2，确认 N9 当前合法卡与具体缺项；不拿历史退役卡填充 | 12-16 09:00 | E1、E2、E6 |
| N17/N16/N19／vv | 12-12 20:15 | 逾期未闭合；各子项独立缺证 | 历史 K-C／K-D／K-A 仅用于映射，当前对应卡未确认 | 已合入驱动或前置不能替代运行；#495/#501 不直接关闭本组 | N17（K-C）：缺依赖 N14 的合格非凸装配全链；N16（K-D）：缺当前 FVM 对 FEM 对照闭合证据；N19（K-A）：缺本次真实运行结果与本地隐私检查闭合证据 | 只读分别核对三个证据集与当前合法卡；N14、真实运行未闭合前不提高通过数；不重起退役 tmax 卡 | 12-16 09:00 | E1、E2、E7、E10 |

## F-1130 专项

| 责任模块／原截止 | 当前状态 | 卡／PR与已合入前置 | 未满足条件 | 下一动作／建议复核 | 证据 |
|---|---|---|---|---|---|
| 产品、ARCH、vv、求解、INFRA／11-30；具体时刻未确认；C13 后续已裁期限 12-11 12:00 | 逾期；按新单未达成，本轮未实跑 | 关联 #481/#491、厚度三档与 Mac highmem；不是新增实现卡 | 下列五项仍有缺口，改单会签不等于验收 | 逐项核对官方路径、三档和托管归档；12-16 09:00 复核，不采用本卡期限 | E1、E2、E6、PR 索引 |

| 条目／责任 | 已有证据与适用边界 | 缺口与下一动作 | 证据 |
|---|---|---|---|
| C9／求解、vv | #481 为 Timoshenko 精度部分前置；历史 WP-2 是回归参考，不能改称独立解析证据 | 查 Q2 官方路径厚度三档、p/GCI、侧车与逐档资源；缺失不能判过 | E6、#481 |
| C12／INFRA、vv、求解 | #491 将精度项纳入托管热力链，只是部分覆盖 | 核对每 PR 生产档全后端实跑、Q2 力学与 skipped=0；单档不能替代三档 | E6、#491 |
| C13／vv、首席 | E1 记 12-14 Mac highmem 再失败；已有配置不是成功运行证据 | 核对 nightly 全链和三档覆盖、完整运行日志，仍缺合格证据 | E1、E2、E6 |
| C14／导入、求解、vv | 数据留本地是约束；没有本轮合格真实运行证据 | 查合法输入等级、官方链与力学三档／资源记录；不降档、不放宽门、不向仓库写真实数据 | E6、E7 |
| V3／ARCH、vv | 比较范围中的未定数值仍开放 | C10 比较及 C11 力学幅值门须有独立参考与有效裁定；不能以“无门”判过 | E6 |

本节只概述现行验收单，没有重新制定 p、GCI、精度或效率门；原截止与后续复核点分开。

## 12/14 演示专项

| 责任模块／原截止 | 当前状态 | 卡／PR与已合入前置 | 未满足条件 | 下一动作／建议复核 | 证据 |
|---|---|---|---|---|---|
| 首席、vv、求解、桌面／12-14，具体时刻未确认 | 到期未达成；真实板热＋翘曲全链未获跑通证据 | RB-1；DEMO-GATE、桌面 s1b、#481/#491 精度与 #482 历史 Mac 粗层记录仅为过程佐证 | RB-1 S09 与真实运行未闭合；FVM 结果桌面端未验证 | 按 RB-1 依赖核对，在获授权的全链证据到位后逐项复判；12-16 09:00 | E1、E6、E7、S2、S5、PR 索引 |

## RB-1 专项

| 责任模块／原截止 | 当前状态 | 卡／PR与已合入前置 | 未满足条件 | 下一动作／建议复核 | 证据 |
|---|---|---|---|---|---|
| vv、求解、首席／12-12 12:00（E2 后续期限） | 逾期；12-14 Mac S09 历史失败保留；本轮未实跑 | `vv-int-rb1-mac-real-board-first-run`；#494 为 box 准备证据，#498/#500 在审，#501 已合入 | W4、临时路径、W5 精度、HRV、首故障语义、运行授权与 S09 后续均须逐项核对 | 先完成前置与范围核对，全部满足后才由获授权执行者验证；12-16 09:00 | E1、E2、E3、E7、S3、PR 索引 |

12-14 13:04 收尾的 Mac 记录是历史实测转述：S09 四项合成 CTest 有三项失败，
未进入真实板 S10+。#494 记录的是另一份 box 准备失败证据，不能当作该 Mac 运行或成功首跑。

| 前置／责任 | 当前证据与缺口 | 下一可执行动作 | 来源 |
|---|---|---|---|
| W4／vv | #498 仍 OPEN；12-14 16:16 的批准仅限均匀温度子条件逐点 ≤4 ULP，不覆盖其他门 | 正常评审，合入后核对相应合成证据；不因批准直接认定 S09 全绿 | PR 索引；`handoff/rulings/w4-uniform-T-ulp-1214.md` |
| 临时路径／vv | #500 仍 OPEN；早间“结果文件为空”不能覆盖现有 PR 状态 | 走正常评审，核对 Mac 合成路径问题的实际修复证据 | E1、PR 索引 |
| W5／求解 | 历史板级精度问题未闭合；合成 w3w5 的通过子项不能替代真实板结果 | 核对 `solve-elastic-accuracy` 的有效范围与现有归档，不在本页搬运真实数值；另按 #502 → w3w5 verify 链处理 | E1、E4、E7 |
| HRV／vv、首席 | #497 当前 HOLD；“可解除”的旧结论撤回 | 补 A/H 只差 P1 的证据或取得有效比较范围裁定；没有证据不运行 HOLD 卡 | E3、PR 索引 |
| 首故障范围／vv、首席 | 当前 `tools/vv/real_case_e2e.py` 的 `_pipeline` 仅在 `--no-resource-retry`、真实数据、timeout 或 signal 条件下停止；普通非零 solve／readback 失败仍有继续路径 | 核对 `handoff/rulings/pr494.md` 的范围裁定；`handoff/drafts/vv-first-fault-stop-1215/` 为未正式放行草稿，不能直接起线 | E7；当前 main 的 `_pipeline` 静态核对 |
| 运行授权／首席、vv | 既有 Mac 批准不代表任意命令或再次真实运行获准；本轮未核齐开工条件 | 按 `vv-int-rb1-mac-real-board-first-run.md` 的 P1–P6 核对：首席提前告知命令、预计时长、峰值内存，涵盖构建、四项合成测试、三条真实运行及是否含 np=2；同输入第二次真实运行另需批准；资源与同机占用条件仍须满足 | E7、该卡「开工条件」「Mac 使用批准边界」 |

## RB-2 专项

| 责任模块／原截止 | 当前状态 | 卡／PR与已合入前置 | 未满足条件 | 下一动作／建议复核 | 证据 |
|---|---|---|---|---|---|
| 网格、求解、vv／当前有效独立截止未确认 | 待合格厚度三档证据；本轮未实跑 | #421/#435 已合入；当前运行卡未确认 | 缺厚度三档 CLI 收敛、侧车及 kz16 Mac 合格证据；配置、报告器存在不等于已运行 | 核对已有归档中的三档、固定面内网格／取样、观测阶与逐档资源；确认合法运行卡和授权；12-16 09:00 | E1、E2、E6、PR 索引 |

## 模块下一步与验收产出

下列是现有依赖顺序和产出要求，不是派卡、唤醒或运行授权。三张新文档卡的交付期均为 12-16 12:00；
不替代上面的产品节点期限。周额度在 12-15 重置、20:11／20:16 后恢复较正常工作范围，
不能据此声称唤醒限频、夜间安静或 slot-keeper 节流参数已恢复旧值（E1）。

| 顺序／模块 | 现行卡与下一动作 | 可复核产出／验收边界 | 证据 |
|---|---|---|---|
| 1／vv、首席、求解 | #498/#500 正常评审；并核对 HRV、W5、首故障范围和运行授权，满足后再验证 RB-1 | 前置头绑定与合成 S09 记录，随后才是获授权的真实全链；不重起 HOLD 卡或退役 tmax 卡 | E1、E3、E7、PR 索引 |
| 2／求解、线性求解 | #502 正常评审 → 合入后 `solve-ls-femvem-e2e-w3w5` 的 verify | 按原门出 W3/W4/W5 证据，候选与基线分开；不重复实现已合入 #501/#495 | E4、PR 索引 |
| 3／网格 | #499 已正常合入 → 核对 `mesh-prism-fragments-from-cut` 的 verify 结果 | E1 的 20:31 加回仅准先 verify；仍需 prism 自身合格证据，不能靠 clip-edge 合入宣称完成 | E1、E9、PR 索引 |
| 独立链／mesh、INFRA、首席 | `mesh-444-occt-gate-rerun` → #444 相关依赖核对 → #439 | OCCT 门与 ci-ok 在所需新 main 上的证据，依既有裁定处理 HOLD；不降低 1e-10 | E8 |
| 耦合 | 新卡 `io-product-stats-consumer-guide`；在 `io/README.md` 追加产品统计消费者说明 | schema `chipcae.io_stats/1.0` 与七键、单位、rank 规约、缺失／坏 JSON 排障和只读标准库示例均与源码一致；不把缺统计当成求解结论 | E1、S4、该卡 |
| 桌面 | 新卡 `desktop-results-recovery-guide`；在 `desktop/README.md` 追加四入口恢复说明 | 菜单 Open Results、作业完成自动打开、面板切步、PNG 导出各有操作／可见结果／恢复动作；固定文案逐字匹配 S5，PNG 缺口如实记录；不声称 GUI／FVM 桌面实跑 | E1、S5、该卡 |
| 产品 | 本卡 `pm-overdue-node-evidence-1215`；交付本页及下列摘要 | 九组各一主行、四专项独立、期限与复核点分开、事实可追溯、摘要不超过 10 行；只新增本文件 | E1、E2、本页证据索引 |

耦合核对细则（S4）：七个统计键为 `ranks`、`write_step_seconds`、`finalize_seconds`、
`last_write_step_seconds`、`write_step_count`、`bytes_written`、`peak_rss_bytes`。
时间为秒、字节字段为 bytes，rank 数／次数为计数；时间、字节和峰值 RSS 跨 rank 取最大值，
`write_step_count` 取 rank 0，次数或字节不一致分别告警。`bytes_written` 不乘 rank 数，
也不等于整个运行目录大小。三处均在 finalize 后调用，只有 rank 0 发布，导出失败只告警；
`io_stats.json` 不进入 manifest。文件缺失、空文件、坏 JSON、未知 schema、缺字段须分别说明，
不能以文件存在代替 N20 性能数据完整性或求解通过判定。

桌面核对细则（S5）：`ResultSession` 的 `step checksum mismatch` 与
`step incomplete; waiting for publication` 原文不得改写为其他产品错误码；
缺失步文件和未完成步对应提示分别为“该步的 VTKHDF 文件不存在，求解可能未完成或已失败”、
“该步尚未写完（complete=false），请等求解结束后再打开”；无原因回退“原因未知”。
`ResultControls.cpp` 的“导出 PNG”回调调用 `view.capture(path)` 后丢弃 bool，
仍有失败提示缺口；可指导用户核查目标文件存在／大小，不能声称面板已有失败提示。
来源标识及截图水印须沿 `writeCapturedPng` 接线核对，MOCK／预计算不能当作真实结果。

## 未核实项与推断边界

- 九组期限已追溯 E2 的首席重定表；F-1130 原节点可定位至 11-30，但具体时刻未确认；演示具体时刻、RB-2 当前独立期限未确认，不补造。
- N14 FEM 最新 verify 尚未取得完成结果；历史局部检查通过不代表广回归闭合，也不拼接不同日期、分支与机器的材料。本轮未运行 81×81 或任何 Mac 命令。
- E5 的远端最新返回运行绑定旧 main，且结论为失败；未获得当前 main 的新增合格 Mac highmem 归档，不能将未取得证据写成新一轮运行失败。
- N9、RB-2 及 K-A/K-C/K-D 的当前有效运行卡未确认；历史映射保留，但不据此重复派发旧卡、替代卡、已合入卡或 HOLD 卡。
- 未取得真实运行产物，本页不判断其文件缺失、内容非法或字段缺失中的哪一种已经发生；这些是后续分别核验的类别。也不以空 PR `reviewDecision` 推定缺少或已有有效独立评审。
- 推断：前置合入可能减少下一轮阻塞，仅此而已；未经运行的 N14、N8、RB-1/RB-2、演示与 F-1130 不提高通过数。桌面恢复操作、水印和失败恢复均只作源码核对，未实跑核实。

## 可并入当天计划的更新摘要

1. main 已至 `4cb2398165ce3d88dd9c8ed3f941255332c5b090`；#495/#496/#501/#499 已合入，仅改变前置状态。
2. #499 曾 REVIEW-CAP／REVIEW_UNAVAILABLE，20:24 正常门恢复后于 20:29:37 合入；prism 仅按现有裁定先 verify。
3. #497 当前头的 HOLD 保持；#498/#500 仍在正常评审，#502 未合入，w3w5 继续等上游。
4. 九组逾期均无新增闭合证据；N14 FEM 已恢复 box verify，当前未获完成结果，旧 NO_RETRY／广回归缺口保留。
5. F-1130 按新单未达成；C9/C12/C13/C14、V3 的缺口分别跟踪，不以历史部分证据判过。
6. 12/14 演示到期未达成；RB-1 保留 12-14 Mac S09 失败，W5、HRV、首故障范围和授权仍须闭合。
7. RB-2 缺厚度三档与 kz16 Mac 证据；N21 的 #444/#439 HOLD 与 OCCT 门独立跟踪。
8. 耦合、桌面、产品三张新文档卡各有明确产出；周额度重置不代表节流参数恢复。
9. 建议 12-16 09:00 复核，状态变化提前核对；不改产品期限、通过数或任何门值，本轮未实跑节点。
