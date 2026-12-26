# 隔离 exec 交接登记

CMake 逐项注册，统一执行 iso.cpp；全部使用真实 Ledger、持久 Store、fork/exec 和真实 PID。
已有 Factory 仅提供明确 synthetic 的上游验证/能力 fixture；不调用 verify_start、poll，
不以 durable_originals 或求解替身作为验收。

| CTest | 断言 |
|---|---|
| iso_roundtrip | 真实账本授权后 exec 验证成功，私有字节非空 |
| iso_forged | FD 上自洽材料引用不存在 attempt，被拒 |
| iso_tampered | 材料尾部增加一个字节，被持久摘要拒绝 |
| iso_process_instance | 修改实例，被拒 |
| iso_attempt_no | 修改 attempt_no，被拒 |
| iso_native_bytes | 修改私有输入字节而摘要不变，被拒 |

Linux 隔离转换器输出 canonical(canonical_case(已验证 case)) 原字节。
这是最小确定性转换，复用已有规范化，不冒称 #596 Reader 格式；正式转换须求解组确认。
Store 根目录 FD 是受信父端独立交付的权限，材料不能选择 Store。
不得给不受信调用方选择 authority FD 的权力，否则它可伪造整个 Store。

补缺用例（tests/iso_gaps.cpp）：
- iso_native_digest_inner：经 Store.commit 授权的内部错误摘要；精确核对拒绝原因。
- iso_pid_barrier_early：父端 callback 尚未返回时真实 exec 子进程尝试获准开始。
- iso_pid_mismatch：持久化另一个真实进程（父进程）的 PID，拒绝子进程。
- iso_pid_barrier_ok：真实子 PID 提交后获准开始。
- iso_reopen_replay：Store.reopen 后撤销授权，旧材料拒绝。
- iso_reopen_superseded：Store.reopen 后持久化替代身份夹具，旧材料拒绝；尚非真实新提交生命周期。
- iso_reopen_ok：Store.reopen 当前授权材料通过。

真实生命周期与恢复对照（tests/iso_lifecycle.cpp、iso_recovery_control.cpp）：
- iso_life_superseded：A 正式提交、真实 executor 完成并正式发布；B 以新 request/design 提交，归档 A；旧 FD 对照放行、正式 receive/start 路径拒绝。
- iso_life_successor：同一生命周期中当前 B 的真实 fork 子进程 receive 和 authorize_start 通过。
- iso_control_noledger_life_superseded：同上输入，无 Store 对照错误放行断言与正式拒绝断言同时成立。
- iso_control_noledger_reopen_replay：复用 reopen_replay 的撤销夹具输入；同一 FD 对照放行、正式拒绝。
- iso_control_noledger_reopen_superseded：复用 reopen_superseded 的替代夹具输入；同一 FD 对照放行、正式拒绝。
对照仅编译进以上新增测试目标，iso_control_noledger.cpp 故意只核材料内部摘要，不读取 Store。
授权自然过期：BLOCKED。现有授权只有 handoff_authorized，无期限和过期判断；不注册虚假过期通过测试，也不新增契约。

PID 实例与已领取句柄（本轮隔离增量）：
- iso_pid_reused：正式 fork/exec 身份提交后，Store 故障注入保持 PID、替换 starttime，开始拒收。
- iso_pid_boot_changed：正式身份提交后替换 boot_id，开始拒收。
- iso_pid_instance_ok：真实 fork/exec 当前 pid/starttime/boot_id 通过。
- iso_claimed_superseded：A receive 保存句柄，A 完成发布后正式提交 B，旧句柄 authorize_start 拒收；无 Store 对照放行。
- iso_claimed_ok：同一正式后继路径当前 B 领取并获准开始。
- iso_claim_race：BLOCKED，尚未实现持久开始许可与正式取代互斥，不注册伪绿竞争测试。上述顺序拒收不代表原子性保证。

Atomic start contract regressions (1226, RED / BLOCKED):
- iso_start_channel_missing: real fork/exec with material/Store FDs only must reject start.
- iso_start_authorized_persisted: a successful start must survive Store reopen as start_authorized.
These are failing contract probes, not delivered atomic authorization or iso_claim_race.

## Parent permission channel (implementation, partial)

`iso_start_authorized_persisted` now inherits an explicit start descriptor and requests
while Ledger is alive; the old probe could not exercise a parent service.
`iso_start_channel_missing` still requires rejection without a channel.
`iso_start_authorized_ok` exercises fork/exec and durable parent permission.
`iso_start_channel_forged` supplies a socket with a forged positive response and must
fail because no parent start transaction exists.

BLOCKED: `iso_claim_race` (200 supersede races) and a deliberately broken concurrency
control copy have not been implemented. These tests do not prove that requirement.
