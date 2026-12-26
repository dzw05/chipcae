# Project identity (internal, UNIX)

Standalone build; no Qt, core, online protocol, or B ledger dependency.
`init PROJECT` creates a new identity store in an existing project directory.
`new-task PROJECT BUSINESS_KEY_JSON` saves the four supplied business-key entries verbatim, marked 待确认; no equivalence or deduplication is inferred.
`new-design PROJECT TASK_ID SOURCE_SHA256 [PARENT_DESIGN_ID]` allocates an immutable version. Repeating the task/source/parent tuple is rejected.
`show PROJECT [TASK_ID DESIGN_ID]` strictly reads the persisted records. Supplying IDs makes missing requested records an error. No command repairs missing records or regenerates existing identity stores.

Business key entries: project_id, analysis_type, comparison_framework, research_purpose. Values must be present and nonempty. These local records are not online fields. Source hashes are lowercase SHA256 strings; the caller remains responsible for hashing the actual source. Parent designs must belong to the same task and project.

All fixtures are synthetic and prevalidation only (不可发布). Editor/preview/submit integration and legacy-job regression remain outside this card. Source original-document support remains UNSUPPORTED.
