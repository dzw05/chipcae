# Project identity (internal, UNIX)

Standalone build; no Qt, core, online protocol, or B ledger dependency.
`init PROJECT` creates a new identity store in an existing project directory.
`new-task PROJECT BUSINESS_KEY_JSON` saves the four supplied business-key entries verbatim, marked 待确认; no equivalence or deduplication is inferred.
`new-design PROJECT TASK_ID SOURCE_SHA256 [PARENT_DESIGN_ID]` allocates an immutable version. Repeating the task/source/parent tuple is rejected.
`show PROJECT [TASK_ID DESIGN_ID]` strictly reads the persisted records. Supplying IDs makes missing requested records an error. No command repairs missing records or regenerates existing identity stores.

Business key entries: project_id, analysis_type, comparison_framework, research_purpose. Values must be present and nonempty. These local records are not online fields. Source hashes are lowercase SHA256 strings; the caller remains responsible for hashing the actual source. Parent designs must belong to the same task and project.

All fixtures are synthetic and prevalidation only (不可发布). Editor/preview/submit integration and legacy-job regression remain outside this card. Source original-document support remains UNSUPPORTED.

`allocations/` contains immutable write-ahead copies of project/task/design allocations. Every reopen compares the complete allocation set and record contents; deleting a design cannot make its version available for reallocation. Interrupted writes leave the store unusable rather than silently repairing it. This detects accidental corruption/deletion, not hostile coordinated modification of both copies. There is no recovery command and no ID reclamation. Temporary files are synced before exclusive link installation and directories are synced afterwards; failures are retained as missing/invalid storage. UUID collision installation is rejected, never retried.

New-project initialization reserves `.chipcae` exclusively. An existing `.chipcae` is never initialized again, including when the entire identity subdirectory was deleted. An interrupted initialization requires operator investigation; this library does not repair it. Deleting the entire `.chipcae` tree removes all local evidence of prior identity and is outside recoverability guarantees.

A 侧库本身是独立库。CTest 1 项内部 12 个合成场景不能当产品真实身份证据。
Qt 只读工程上下文包装可通过 show 回读身份；缺失或损坏时清空快照并返回失败。
普通窗口 Open、网格 Preview 和旧作业保持身份库接入前的行为，不自动 init。
正式 I25 比较入口必须另行绑定工程/任务/版本身份，不能把普通网格 Preview
当作正式比较入口，也不能以 project-only 的 show 结果代替完整三 ID 快照。
仍缺：真实新建工程显式 init 入口、RevisionEditorWidget 的生产服务组装、
规范任务解析、新任务/新设计分配、实际源 SHA 与父版封存、preview/submit 同快照接线。
本轮不是完整产品身份验收。Mac 编译与运行结果一律 UNVERIFIED。
