#pragma once
#include "ledger.hpp"

namespace chipcae::screen {
// Product integrations only. Missing upstream authority keeps admission closed.
// original_root: read-only upstream original area <original_root>/sha256/<source_hash>.
// Empty (the default, and what main.cpp passes today) keeps the source gate UNSUPPORTED.
Adapters production_adapters(const std::filesystem::path& root,
                             const std::filesystem::path& original_root = {});
int native_worker(const std::filesystem::path& root);
}
