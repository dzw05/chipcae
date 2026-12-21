#pragma once
#include <cstddef>
#include <filesystem>
#include <jsoncons/json.hpp>
#include <span>
#include <string>
#include <vector>
namespace chipcae::io::screen_receipt {
using Json = jsoncons::ojson;
struct Limits {
    std::size_t json_bytes = 1 << 20;
    std::size_t depth = 128;
    std::size_t block_bytes = 8 << 20;
    std::size_t merge_records = 8192;
};
struct Diagnostic {
    std::string code, object, field, reason;
};
struct ValidationReport {
    std::vector<Diagnostic> diagnostics;
    Json outcomes = Json(jsoncons::json_array_arg);
    Json provenance = Json(jsoncons::json_array_arg);
    std::vector<std::string> publication_blockers;
    bool eligible = false;
};
struct BlockHeader {
    std::string path, dtype;
    std::vector<std::size_t> shape;
    std::size_t offset = 0;
};
// Bytes are a bounded contiguous span in logical little-endian row order.
struct Block {
    BlockHeader header;
    std::span<const std::byte> bytes;
};
class CodecError : public std::runtime_error {
public:
    Diagnostic diagnostic;
    explicit CodecError(Diagnostic value)
        : std::runtime_error(value.reason), diagnostic(std::move(value)) {}
};
} // namespace chipcae::io::screen_receipt
