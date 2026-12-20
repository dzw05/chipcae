#include <chipcae/io/screen_receipt/codec.hpp>
#include <cmath>
#include <set>
namespace chipcae::io::screen_receipt {
namespace {
struct StrictSax : nlohmann::json_sax<Json> {
    std::vector<std::set<std::string>> objects;
    std::size_t depth = 0, max_depth;
    std::string reason;
    explicit StrictSax(std::size_t limit) : max_depth(limit) {}
    bool fail(std::string text) {
        reason = std::move(text);
        return false;
    }
    bool null() override { return true; }
    bool boolean(bool) override { return true; }
    bool number_integer(number_integer_t v) override {
        return (v >= -9007199254740991LL && v <= 9007199254740991LL) || fail("unsafe integer");
    }
    bool number_unsigned(number_unsigned_t v) override {
        return v <= 9007199254740991ULL || fail("unsafe integer");
    }
    bool number_float(number_float_t v, const string_t&) override {
        return std::isfinite(v) || fail("nonfinite number");
    }
    bool string(string_t&) override { return true; }
    bool binary(binary_t&) override { return fail("binary JSON is forbidden"); }
    bool start_object(std::size_t) override {
        objects.emplace_back();
        return ++depth <= max_depth || fail("depth limit");
    }
    bool key(string_t& key) override {
        return objects.back().insert(key).second || fail("duplicate key: " + key);
    }
    bool end_object() override {
        objects.pop_back();
        --depth;
        return true;
    }
    bool start_array(std::size_t) override { return ++depth <= max_depth || fail("depth limit"); }
    bool end_array() override {
        --depth;
        return true;
    }
    bool parse_error(std::size_t position,
                     const std::string&,
                     const nlohmann::detail::exception&) override {
        return fail("invalid JSON syntax or UTF-8 at byte " + std::to_string(position));
    }
};
} // namespace
Json parse_json(std::string_view bytes, const Limits& limits) {
    if (bytes.size() > limits.json_bytes || bytes.starts_with("\xef\xbb\xbf"))
        throw CodecError({"INPUT_INVALID", "json", "/", "size limit or forbidden BOM"});
    StrictSax sax(limits.depth);
    if (!Json::sax_parse(bytes.begin(), bytes.end(), &sax))
        throw CodecError({"INPUT_INVALID", "json", "/", sax.reason});
    return Json::parse(bytes.begin(), bytes.end());
}
std::size_t block_size(const BlockHeader& h, const Limits& limits) {
    std::size_t size = h.dtype == "u1" ? 1 : 8;
    if ((h.dtype != "u1" && h.dtype != "f8" && h.dtype != "i8") || h.shape.empty())
        throw CodecError(
            {"INTEGRITY_FAILED", "artifacts/audit.h5", "/files/0", "invalid block type or rank"});
    for (auto n : h.shape) {
        if (n > limits.block_bytes / size)
            throw CodecError({"INTEGRITY_FAILED",
                              "artifacts/audit.h5",
                              "/files/0",
                              "block product exceeds limit"});
        size *= n;
        if (size == 0)
            return 0;
    }
    return size;
}
} // namespace chipcae::io::screen_receipt
