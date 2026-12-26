# G1–G5 补齐方案（wire3）

基线 7fe0f81fc071be5d1f891290744c8f77d2f566c3；本刀仅依赖实测及方案，不写接通代码。以下 file:line 均为该基线的仓库相对路径。责任为建议分工，尚未取得各组工期承诺。

时间口径：均从 2026-12-26 16:30 北京时间起算，均为估算；假设各责任组在起点可投入，合法原件和生产记录同时齐备，且现有格式能表达全部必需数据。外部实物若晚到，依赖它的产物顺延，不能把时刻当作发布承诺。估计行数仅为实现改动，不含后续验证；各项完成还须既有验收和独立验证，本刀不改测试或门限。

## G1 main → Ledger::handle

现状：jobmgr/src/main.cpp:225、240 → dispatch(:179)，submit(:196) 和 poll(:219) 调 LocalJobManager；jobmgr/screen_ledger/ledger.cpp:261 是孤立的 Ledger::handle。生产 Adapters 尚未装配，链接库不能补上调用。

方案：在现有产品命令分派接收原样 screen/1 envelope，构造持久 Ledger 和可信 Adapters 后调用 handle，沿用 protocol.cpp:193、237、244–255 的身份校验、现有回复与拒绝格式。source/validate/capability/plan/preview_lookup 绑定已有实现和原件读取，不从 wire 选择可信适配器，不虚构 design_id。

文件及行数估算：jobmgr/src/main.cpp 40–70 行；新增 jobmgr/src/screen_adapters.cpp 150–220 行及内部头 20–30 行；jobmgr/CMakeLists.txt 3–8 行。复用 ledger.hpp:10–31，不改冻结接口。

负责组：耦合与并行主责，应用提供入口和原件查询。依赖：无前序 G 项；完整运行依赖 G2–G5。并行：可与 G2、G3、G4、G5 的适配实现并行。外部实物：合法 design_id 原件及 project/task/request 绑定、真实输入、能力/预览/方法锁和授权记录。最早产物：估算 17:30（+60 分钟），为入口及适配装配提交，不代表合法发布。

## G2 可信观察器 → Ledger::poll

现状：jobmgr/src/main.cpp:219 的 LocalJobManager::poll 与 ledger.cpp:944 的 Ledger::poll 不同；后者经 :949 settle（:911）及 :957 publish（:982），缺少生产可信观察器。ledger.hpp:18–20、31 提供 verify_start/verify_result/verify_exit/observations。

方案：由产品进程管理生命周期收集 start 通道、进程身份、退出状态、进程树及锁释放证据，调用 Ledger::poll；独立观察器校验原始记录，复用 evidence.cpp 和现有 Json 证据格式。证据不足沿用拒绝路径，不能由请求字段自证退出或清锁。轮询和恢复沿用 Store 持久状态及 attempt/generation 身份。

文件及行数估算：jobmgr/src/screen_adapters.cpp 160–240 行，jobmgr/src/main.cpp 20–40 行；必要内部观察器实现 jobmgr/src/screen_observer.cpp 100–160 行及头 15–25 行，jobmgr/CMakeLists.txt 3–5 行。

负责组：耦合与并行主责，独立验证复核观察证据。依赖：G1 提供 Ledger 生命周期，G3 提供真实启动证据，结果发布依赖 G5。并行：观察实现可与 G1/G3/G4/G5 并行，最终联调需这些依赖。外部实物：实际启动/退出记录、进程树清理与锁释放原件、重启恢复记录。最早产物：估算 18:00（+90 分钟），为观察适配及 G1/G3 联调证据；发布核验待 G5。

## G3 产品启动 → native execute_preparation

现状：ledger.cpp:855–873 有 launch_start 回调；verified_submission_v1.cpp:59、105、133 有 receive、require_native_input、authorize_start；产品没有调用 native.cpp:117 execute_preparation，native.cpp:114 execute 仍返回 false。

方案：生产 launch_start 继承既有 material/store/start 描述符，在可信子进程使用 receive → require_native_input → authorize_start；按既有 Preparation 和 attempt 目录约束调用 execute_preparation，保持一次 claim、开始落盘与授权顺序，失败沿用 failure.json。能力仍按真实能力声明，不提前把 preparation 结果标为可发布。G5 摘要语义修正是实际执行前置。

文件及行数估算：jobmgr/src/screen_adapters.cpp 70–110 行；jobmgr/src/main.cpp 或独立内部 native 入口 60–100 行；jobmgr/CMakeLists.txt 3–8 行。只使用既有描述符接口及 Preparation 格式。

负责组：耦合与并行主责，求解器支持 native。依赖：G1 的适配装配、G5 的摘要修正子项；正式 receipt 依赖 G4。并行：启动器可与 G2/G4/G5 并行；不等待 G5 完整核验模块，但不得绕过摘要检查。外部实物：授权提交原件、可信 Store、真实 input.native 和完整身份绑定。最早产物：估算 17:45（+75 分钟），为可信启动路径提交及开始证据，不含最终发布。

## G4 native → write_receipt

现状：native.cpp:159 仅拿到 solve 返回 CSV；:166–171 写 eligible=false、preparation_only=true 的占位 receipt。product_adapter.hpp:11–16 的 ParsedProduct 只暴露 solve，product_adapter.cpp:12–35 内持有 Frame/Problem；io/screen_receipt/src/receipt.cpp:506 有 write_receipt，codec.hpp:8–13 接收 input/geometry/model/context。

方案：从既有求解结果提取真实生产数组、几何、模型与审计信息，在内部 product_adapter 实现 codec 所需既有 Json/附件格式，复用 write_receipt 事务落盘，替换 :166–171。提供 origin、preview_snapshot、方法/能力及原件 context；不把 CSV 当生产数组，不合成通过标志，不增加替代 receipt 格式。内部 adapter 可增加取数方法，但不改公开冻结 codec 接口；若现有求解器缺失必需审计数据，保留关闭状态并向架构组报实物缺口。

文件及行数估算：apps/chipcae-screen/native/src/product_adapter.hpp 15–30 行、product_adapter.cpp 180–280 行、native.cpp 50–90 行、native/CMakeLists.txt 3–8 行（补直接 codec 依赖）。

负责组：求解器主责生产数据，应用/导入材料负责 codec 映射，耦合与并行集成。依赖：完整可信 context（G1/G3），数据适配开发无需等待它们。并行：可与 G1/G2/G3/G5 核验开发并行。外部实物：真实生产全数组、几何/模型/材料记录、合法 design_id、方法锁/能力/预览原件和数据量预算。最早产物：估算 19:00（+150 分钟），为正式 codec 输出及 readback 实物；缺数组则此时间不能兑现。

## G5 生产核验、封存与摘要语义

现状：ledger.cpp:996–998 调缺失的 verify_result；:1001–1012 要求独立退出/清树/清锁和 receipt_bytes/files/cost，:1062–1073 封存文件与 receipt/cost。receipt.cpp:583 read_receipt 是独立核验 leaf。native.cpp:138 将 raw hash 对比 input_hash，而 canonical.cpp:241 的 input_hash 是 digest("input", payload)；verified_submission_v1.cpp:97、105–109 已用 native_input_sha256 验证原始字节。

方案：先复用 VerifiedSubmission 的原始字节摘要核验，把 input_hash 保留为现有类型化输入身份，不互换字段、不改变摘要算法和冻结格式。通过可信接收路径校验 raw bytes，再将原有 binding 的 input_hash 传给 Preparation；若 Preparation 内部缺必要信息，仅在内部构造层传递既有字段，绝不删除完整性检查。生产 verify_result 使用原件 input/context 调 read_receipt，构造既有 verified/receipt_bytes/files/cost 回复，绑定 G2 的独立执行证据；由 Ledger 原有 seal_file、Store install 与 read_result 回读完成封存，核验失败关闭发布。

文件及行数估算：native.cpp 15–35 行，native 内部 Preparation 定义/构造 10–25 行（仅在确认未冻结后）；jobmgr/src/screen_adapters.cpp 120–180 行；复用 receipt.cpp 和 publication.cpp，不改冻结格式、阈值和算法。若所需构造字段属于冻结接口，报架构裁定，不擅自修改。

负责组：耦合与并行主责，应用/导入材料支持 receipt，独立验证负责生产复核，架构集成处理冻结接口疑点。依赖：摘要修正子项可先做（供 G3）；完整验收依赖 G2 进程实物与 G4 正式 receipt，装配依赖 G1。并行：摘要及 read_receipt 适配可独立开发，最终封存串接 G2/G4 后进行。外部实物：全部生产 receipt/附件/原始 input/context、独立退出/进程树/锁记录、原件授权与方法双签、成本记录。最早产物：摘要修正估算 17:15（+45 分钟）；完整生产核验与封存证据估算 19:30（+180 分钟）。

UNVERIFIED：main 到 Ledger/native/codec 的生产调用链、可信观察器、真实生产数组及上下文、合法身份/授权/方法锁/双签实物、独立进程清理和成本记录、A′/B 重求解、R 号发布、全量 CTest、性能测试与正式验卡。本刀 tests-off 构建结果另见 build-off.log，不能代替上述生产核验。责任组、工期及外部数据到达时间尚待落实。
