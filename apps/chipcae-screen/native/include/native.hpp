#pragma once
#include <filesystem>
#include <functional>
#include <string>

namespace chipcae::screen::native_v1 {
std::string capabilities();
// Production dispatch fails closed until ledger and external dual signatures exist.
bool execute(const std::filesystem::path& attempt);
// Preparation only: binding JSON contains the complete identity keys from N0 3.3.
// This API does not establish ledger authorization, eligibility or publication.
struct Preparation {
    std::string binding_json;
    std::function<void(const std::string&)> persistence_checkpoint;
};
bool execute_preparation(const std::filesystem::path& attempt, const Preparation&);
// TODO #566: read request/intent, validate preview_snapshot and recompute command_hash.
// TODO import-pipeline and trace-solver: adapt versioned input objects after merge.
// 待裁：契约 §3.3 要求写在原生求解函数内部；本轮只写在 native/ 最后入口。
} // namespace chipcae::screen::native_v1
