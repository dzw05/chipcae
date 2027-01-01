# 方法锁可信验签适配器

依据 method-lock-trust-adapter-1225.md，SHA-256
`23a6117d179308df84037cb8c4d56c3594a5ddee5f43375e3553f9a0138274f6`。
生产 allowed_signers 是零字节文件，其 SHA-256 在 trust.py 固定；没有生产身份或密钥。
默认 load_locks(request) 行为保持不变。注入 SSHTrustVerifier 也因空名单而
UNVERIFIED。测试只在 TemporaryDirectory 内生成和删除密钥，以 mock 替换摘要常量；
生产接口不提供传入摘要的参数。SIGNED 只表示签名已核，dispatch 和 eligible 仍为 false。

外部索引为 request.signatures 数组，每项包含 method、capability_version、sha256、
signatures；最后一项是两个 {identity, role, signature} 对象，signature 为 SSHSIG 文本。
索引在清单之外，二元键必须唯一。受信身份 solver/verifier 分别固定对应求解/验证角色，
allowed_signers 每行是 identity ssh-ed25519 base64-key 三列。任何未来生产名单变化需另行审批。
被签消息为设计指定的域前缀、方法、能力版本、原字节摘要，用 NUL 分隔；
OpenSSH namespace 固定 chipcae-checker-lock。名单先核摘要再复制到临时文件验签。

未来独立审计对象的形态参考 solver-audit.md（tree 9361c66b），摘要
`08b8e4a45fa9f7347d356806367da63affbdf11f98821f2b99e9c819f45830e8`。
这里只引用摘要，未复制审计内容，也未签认实际求解器结果。

## 反例与错误码

test_trust.py 的编号逐项对应以下 13 类；设计第四节的 trust=None 和 JSON 声明合为
第 13 类，以纳入第二节要求的缺签名；两种分支均有断言。

| 编号 | 类别 | code |
|---|---|---|
| 01 | 缺签名 | UNSUPPORTED |
| 02 | 仅单签 | UNSUPPORTED |
| 03 | 同钥匙或同身份重复签 | UNSUPPORTED |
| 04 | 身份不在名单 | UNSUPPORTED |
| 05 | 角色错误 | UNSUPPORTED |
| 06 | 摘要/原字节改变（含重算摘要但沿用旧签名） | INTEGRITY_FAILED |
| 07 | 方法不符 | INTEGRITY_FAILED |
| 08 | 能力版本不符 | INTEGRITY_FAILED |
| 09 | 名单篡改 | INTEGRITY_FAILED |
| 10 | 验证器异常 | INTEGRITY_FAILED |
| 11 | 签名截断 | INTEGRITY_FAILED |
| 12 | namespace 不符 | INTEGRITY_FAILED |
| 13 | 无注入、JSON 自称已签 | 无 code，保持旧行为 UNVERIFIED |

另测正例、缺必需键 INPUT_INVALID、重复二元键 INTEGRITY_FAILED、生产名单为空。
错误码出处：handoff/codex-1219/n0-contract-v3/protocol.md:68（§4.1），
:45（INPUT_INVALID），:54（INTEGRITY_FAILED 的摘要/唯一性/绑定），
设计 method-lock-trust-adapter-1225.md 第二节的失败即拒规则。
首次本机 CTest 147 项中 146 通过；重复身份测试未恢复已篡改的名单，导致摘要错误
先于身份检查。修正测试隔离后再验，原失败保留在会话执行记录，不隐去失败。

本机验证：`cmake -S tests/vv/screen_equivalence_gate -B build-trust -DCMAKE_BUILD_TYPE=Release`，
`cmake --build build-trust`，`ctest --test-dir build-trust --output-on-failure`；
CTest 1/1 通过，内部 147/147（126 冻结向量、4 原回归、17 新增），无跳过。
