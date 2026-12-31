#pragma once
#include "protocol.hpp"
namespace chipcae::screen {
// These originals must have been read and authenticated by the read-only adapter.
void validate_lock_bindings(const Json& object, std::string_view trusted_original_digest);
bool matching_start(const Json& attempt, const Json& evidence);
} // namespace chipcae::screen
