#include <bit>
#include <chipcae/io/screen_receipt/codec.hpp>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>

using namespace chipcae::io::screen_receipt;
namespace {
std::string decode(const std::string& hex) {
    std::string bytes;
    if (hex.size() % 2)
        throw std::runtime_error("odd hex input");
    for (std::size_t i = 0; i < hex.size(); i += 2)
        bytes += static_cast<char>(std::stoul(hex.substr(i, 2), nullptr, 16));
    return bytes;
}
std::string encode(std::string_view bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    for (unsigned char c : bytes) {
        hex += digits[c >> 4];
        hex += digits[c & 15];
    }
    return hex;
}
Json rejection(const Diagnostic& d) {
    return Json{
        jsoncons::json_object_arg,
        {{"ok", false},
         {"publication_blocked", true},
         {"errors",
          Json(jsoncons::json_array_arg,
               {Json{jsoncons::json_object_arg,
                     {{"code", d.code},
                      {"affected_object", Json{jsoncons::json_object_arg, {{"id", d.object}}}},
                      {"field", d.field},
                      {"reason", d.reason}}}})}}};
}
} // namespace
Json receipt_under_test(const Json& r) {
    try {
        const std::string op = r.at("operation").as<std::string>();
        Json result = Json();
        if (op == "write_receipt") {
            auto ctx = r.get_value_or<Json>("context", Json());
            const auto failure = r.get_value_or<std::string>("fail_at", std::string{});
            result = write_receipt(r.at("path").as<std::string>(),
                                   r.at("case"),
                                   r.get_value_or<Json>("geometry", Json()),
                                   r.get_value_or<Json>("model", Json()),
                                   ctx,
                                   [&](std::string_view point) {
                                       if (point == failure)
                                           throw std::runtime_error(
                                               "injected persistence fault at " + failure);
                                   });
        } else if (op == "read_receipt") {
            result = read_receipt(r.at("path").as<std::string>(),
                                  r.at("expected_case"),
                                  r.get_value_or<Json>("expected_context", Json()));
        } else if (op == "hash") {
            const std::string kind = r.at("kind").as<std::string>();
            const std::string bytes =
                r.contains("raw_hex") ? decode(r.at("raw_hex").as<std::string>()) : "";
            result["sha256"] =
                kind == "source"
                    ? byte_hash(bytes)
                    : typed_hash(kind, r.contains("raw_hex") ? parse_json(bytes) : r.at("payload"));
        } else if (op == "parse_json")
            result["value"] = parse_json(decode(r.at("raw_hex").as<std::string>()));
        else if (op == "canonical")
            result["utf8_hex"] =
                encode(canonical(parse_json(decode(r.at("raw_hex").as<std::string>()))));
        else if (op == "field_hash") {
            std::string bytes;
            for (const auto& chunk : r.at("chunks").array_range())
                for (const auto& d : chunk.array_range()) {
                    auto bits = std::bit_cast<std::uint64_t>(d.as<double>());
                    for (int i = 0; i < 8; ++i)
                        bytes += static_cast<char>(bits >> (8 * i));
                }
            result["sha256"] = byte_hash(bytes);
        } else if (op == "f8_roundtrip") {
            result["bits"] = Json(jsoncons::json_array_arg);
            for (const auto& text : r.at("bits").array_range()) {
                auto bits = std::stoull(text.as<std::string>(), nullptr, 16);
                double d = std::bit_cast<double>(bits);
                if (!std::isfinite(d))
                    throw std::runtime_error("nonfinite roundtrip input");
                // JSON serialization must retain f8 type as well as shortest round-trip digits.
                auto parsed = parse_json(Json(d).to_string());
                std::ostringstream out;
                out << std::hex << std::setfill('0') << std::setw(16)
                    << std::bit_cast<std::uint64_t>(parsed.as<double>());
                result["bits"].push_back(out.str());
            }
        } else if (op == "model_roundtrip") {
            result["model"] = parse_json(r.at("model").to_string());
            result["eligible"] = false;
        } else if (op == "inspect_sources")
            result = inspect_sources(r.at("case"), r.at("cells"), r.at("rows"));
        else if (op == "search_dies")
            result = search_dies(r.at("case"), r.at("cells"));
        else if (op == "probe_merge")
            result = merge_probes(r.at("probes"), r.at("cells"));
        else if (op == "material_association")
            result = material_cv_ids(
                r.at("case"), r.at("geometry").at("cells"), r.at("material_id").as<std::string>());
        else if (op == "hmm_nonfinite") {
            auto audit = r.at("audit");
            const auto field = r.at("nonfinite_field").as<std::string>();
            audit.at(field).at(0) = field == "x_K" ? std::numeric_limits<double>::quiet_NaN()
                                                   : std::numeric_limits<double>::infinity();
            result = project_hmm_load(audit);
        } else if (op == "hmm_roundtrip")
            result = project_hmm_load(r.at("audit"));
        else if (op == "temperature")
            result = temperature(r.at("kind").as<std::string>(),
                                 r.at("native_value").as<double>(),
                                 r.at("ambient_C").as<double>(),
                                 r.at("stress_free_C"),
                                 r.at("reported_C").as<double>());
        else if (op == "numerical_gate") {
            std::vector<double> limits;
            if (r.contains("applicable_limits_hex"))
                for (const auto& s : r.at("applicable_limits_hex").array_range())
                    limits.push_back(std::stod(s.as<std::string>()));
            result = numerical_gate(r.at("gate").as<std::string>(),
                                    std::stod(r.at("value_hex").as<std::string>()),
                                    r.at("mandatory_evidence").as<bool>(),
                                    limits);
        } else if (op == "numerical_checks") {
            if (r.contains("side_W")) {
                for (const char* side : {"xmin", "xmax", "ymin", "ymax"})
                    result["side_status"][side] =
                        numerical_gate(side, r.at("side_W").at(side).as<double>(), true)["status"];
            }
            result["accepted"] = false;
            result["status"] = r.get_value_or<std::string>("mandatory_evidence",
                                                           std::string("UNVERIFIED")) == "CONFLICT"
                                   ? "CONFLICT"
                                   : "UNVERIFIED";
            result["provenance"] =
                Json(jsoncons::json_array_arg, {"external method locks required"});
            result["publication_blockers"] =
                Json(jsoncons::json_array_arg, {"mandatory evidence not independently verified"});
        } else if (op == "verify_method")
            result = verify_method(r.at("method").as<std::string>(),
                                   r.at("capability_version").as<std::string>(),
                                   r.at("external_locks"));
        else if (op == "validate_block_header") {
            block_size(BlockHeader{r.at("dataset").as<std::string>(),
                                   r.at("dtype").as<std::string>(),
                                   r.at("shape").as<std::vector<std::size_t>>(),
                                   0});
        } else if (op == "stream_roundtrip")
            result = stream_sort(r.at("source").as<std::string>(),
                                 r.at("destination").as<std::string>(),
                                 r.at("merge_run_records").as<std::size_t>());
        else
            throw CodecError({"UNSUPPORTED", "A1", "/binding/method", "unknown fixture operation"});
        result["ok"] = true;
        return result;
    } catch (const CodecError& e) {
        return rejection(e.diagnostic);
    } catch (const std::exception& e) {
        return rejection({"INPUT_INVALID", "json", "/", e.what()});
    }
}
