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
