#pragma once
#include "store.hpp"
namespace chipcae::screen {
struct SealedFile {
    std::string name, sha256;
    std::uintmax_t bytes = 0;
};
// Match every receipt dependency to the read-only verifier copy before installation.
void validate_result_files(const Json& declared, const Json& verified);
// Seal authenticated regular files before constructing a result transaction.
SealedFile seal_file(Store& store,
                     const std::filesystem::path& source,
                     std::string_view destination,
                     std::string_view expected_digest);
bool verify_sealed(const Store& store, const SealedFile& file);
} // namespace chipcae::screen
