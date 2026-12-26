# wire5 结果：部分完成，等待架构裁定

仅本地提交，未推送。

- 81f3888：native 兼容证据。当前 44c3dcd4 的 25 项测试中 21 通过、4 失败，CTEST_EXIT=8；7fe0f81 基线 25 项全通过，CTEST_EXIT=0。四项失败由 7884d2e8 摘要修正引入：既有测试提供 raw input_hash，缺少 native_input_sha256。未改测试、期望值、阈值或摘要算法。详见 wire5/native-conclusion.md。首次漏目标和后续漏 CLI 依赖的失败原样保留，最终补齐依赖后的日志为 wire5/native-tests.log。
- cb9d4e9：capability 返回 native_v1::capabilities() 的真实声明，仍为 dispatchable=false，未生成锁或双签。source 最小真实实现未完成，不将此提交称作 capability/source 完整实现。
- tests OFF 增量构建 chipcae-jobmgr：BUILD_EXIT=0；clang-format 23.1.5 检查 FORMAT_EXIT=0。构建使用 boxmem、普通 cmake 和 -j1；提交后开启自动路由，shim 因 TRACE_READER 配置不支持 BF1 回退 box，非远端 Release 重构建。
- A′ 原始 input.native 只读载入 /tmp 的诊断 envelope，未复制进仓库；请求、Store 和所有中间二进制均位于 /tmp。wire5/submit-aprime.log 保存原样 stdout/stderr 和 SUBMIT_EXIT=0。业务状态 rejected/INPUT_INVALID，实际先停 /project_id：缺合法上游 project/task/design 绑定，未到预期 design_id 原件查询门。request_id 是本次诊断请求标识，未生成 design_id、任务号或哈希替身。不能据此证明 source 或 capability 的成功路径。
- G5 生产 verify_result 未完成：没有构造 verified/receipt_bytes/files/cost 回复，没有修改 Ledger seal/install/read_result。nm 执行 NM_EXIT=0，但 read_receipt 搜索退出 1，无该符号定义；wire5/nm-g5.txt 是完整原始 nm 输出，不能作为 G5 实现证明。

## 架构阻断与未完成

详见 wire5/architecture.md。现有 production_adapters(root) 没有 Ledger Store 读取能力；第二个同 root Store 与 Ledger writer.lock 冲突。尚无合法上游 design 原件的查询引用约定，也无完整可信 receipt context、双签外部锁、独立退出/清树/清锁和成本来源。不能新增原件格式、从待核验 receipt 自证 context，或用测试 Factory 作为生产实现。需架构确认既有可信读取与原件提供通道；若需调整冻结接口，应另行裁定。本次按禁止修改冻结接口的要求停止 source/G5 实现，未提交虚假的 G5 接线。

UNVERIFIED：真实 source 查询、完整 G1 准入、合法 design_id 原件与绑定、生产 verify_result/read_receipt、G2 独立观察、G4 正式生产数组与 receipt、完整封存回读、result_id/native_mesh_sig 合法发布、A′/B 重求解、远端 Release 重构建、全量 CTest、性能测试和正式验卡。native 兼容回归仍存在，不能发布。
