#pragma once
#include "ledger.hpp"

namespace chipcae::screen {
// Product integrations only. Missing upstream authority keeps admission closed.
Adapters production_adapters(const std::filesystem::path& root);
int native_worker(const std::filesystem::path& root);
} // namespace chipcae::screen
