#include <chipcae/io/screen_receipt/codec.hpp>
#include <cmath>
#include <jsoncons/json_cursor.hpp>
#include <jsoncons/json_decoder.hpp>
#include <set>
namespace chipcae::io::screen_receipt {
Json parse_json(std::string_view bytes, const Limits& limits) {
    auto invalid = [](std::string reason) {
        throw CodecError({"INPUT_INVALID", "json", "/", std::move(reason)});
    };
    if (bytes.size() > limits.json_bytes || bytes.starts_with("\xef\xbb\xbf"))
        invalid("size limit or forbidden BOM");
    using Event = jsoncons::staj_event_type;
    std::vector<std::set<std::string>> keys;
    std::size_t depth = 0;
    jsoncons::json_decoder<Json> decoder;
    try {
        jsoncons::json_options options;
        options.allow_comments(false);
        jsoncons::json_string_cursor cursor(bytes, options);
        for (; !cursor.done(); cursor.next()) {
            const auto& event = cursor.current();
            auto kind = event.event_type();
            if (kind == Event::begin_object || kind == Event::begin_array) {
                if (++depth > limits.depth)
                    invalid("depth limit");
                if (kind == Event::begin_object)
                    keys.emplace_back();
            } else if (kind == Event::end_object || kind == Event::end_array) {
                --depth;
                if (kind == Event::end_object)
                    keys.pop_back();
            } else if (kind == Event::key) {
                auto key = event.get<std::string>();
                if (!keys.back().insert(key).second)
                    invalid("duplicate key: " + key);
            } else if (event.tag() == jsoncons::semantic_tag::bigint ||
                       ((kind == Event::int64_value || kind == Event::uint64_value) &&
                        std::abs(event.get<double>()) > 9007199254740991.)) {
                invalid("unsafe integer");
            } else if (event.tag() == jsoncons::semantic_tag::bigdec ||
                       (kind == Event::double_value && !std::isfinite(event.get<double>())))
                invalid("nonfinite number");
            std::error_code ec;
            event.send_json_event(decoder, cursor.context(), ec);
            if (ec)
                invalid(ec.message());
        }
        cursor.check_done();
        if (!decoder.is_valid())
            invalid("invalid JSON document");
        return decoder.get_result();
    } catch (const jsoncons::json_exception& e) {
        throw CodecError({"INPUT_INVALID", "json", "/", e.what()});
    }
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
