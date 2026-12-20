#include <bit>
#include <chipcae/io/screen_receipt/codec.hpp>
#include <cmath>
#include <iomanip>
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
    return Json{{"ok", false},
                {"publication_blocked", true},
                {"errors",
                 Json::array({Json{{"code", d.code},
                                   {"affected_object", {{"id", d.object}}},
                                   {"field", d.field},
                                   {"reason", d.reason}}})}};
}
} // namespace
Json receipt_under_test(const Json& r) {
    try {
        const std::string op = r.at("operation");
        Json result = Json::object();
        if (op == "hash") {
            const std::string kind = r.at("kind");
            const std::string bytes = r.contains("raw_hex") ? decode(r.at("raw_hex")) : "";
            result["sha256"] =
                kind == "source"
                    ? byte_hash(bytes)
                    : typed_hash(kind, r.contains("raw_hex") ? parse_json(bytes) : r.at("payload"));
        } else if (op == "parse_json")
            result["value"] = parse_json(decode(r.at("raw_hex")));
        else if (op == "canonical")
            result["utf8_hex"] = encode(canonical(parse_json(decode(r.at("raw_hex")))));
        else if (op == "field_hash") {
            std::string bytes;
            for (const auto& chunk : r.at("chunks"))
                for (double d : chunk) {
                    auto bits = std::bit_cast<std::uint64_t>(d);
                    for (int i = 0; i < 8; ++i)
                        bytes += static_cast<char>(bits >> (8 * i));
                }
            result["sha256"] = byte_hash(bytes);
        } else if (op == "f8_roundtrip") {
            result["bits"] = Json::array();
            for (const std::string text : r.at("bits")) {
                auto bits = std::stoull(text, nullptr, 16);
                double d = std::bit_cast<double>(bits);
                if (!std::isfinite(d))
                    throw std::runtime_error("nonfinite roundtrip input");
                // JSON serialization must retain f8 type as well as shortest round-trip digits.
                auto parsed = parse_json(Json(d).dump());
                std::ostringstream out;
                out << std::hex << std::setfill('0') << std::setw(16)
                    << std::bit_cast<std::uint64_t>(parsed.get<double>());
                result["bits"].push_back(out.str());
            }
        } else if (op == "model_roundtrip") {
            result["model"] = parse_json(r.at("model").dump());
            result["eligible"] = false;
        } else if (op == "inspect_sources")
            result = inspect_sources(r.at("case"), r.at("cells"), r.at("rows"));
        else if (op == "search_dies")
            result = search_dies(r.at("case"), r.at("cells"));
        else if (op == "probe_merge")
            result = merge_probes(r.at("probes"), r.at("cells"));
        else if (op == "material_association")
            result = material_cv_ids(
                r.at("case"), r.at("geometry").at("cells"), r.at("material_id").get<std::string>());
        else if (op == "hmm_roundtrip")
            result = project_hmm_load(r.at("audit"));
        else if (op == "temperature")
            result = temperature(r.at("kind").get<std::string>(),
                                 r.at("native_value"),
                                 r.at("ambient_C"),
                                 r.at("stress_free_C"),
                                 r.at("reported_C"));
        else if (op == "numerical_gate") {
            std::vector<double> limits;
            if (r.contains("applicable_limits_hex"))
                for (const std::string s : r.at("applicable_limits_hex"))
                    limits.push_back(std::stod(s));
            result = numerical_gate(r.at("gate").get<std::string>(),
                                    std::stod(r.at("value_hex").get<std::string>()),
                                    r.at("mandatory_evidence"),
                                    limits);
        } else if (op == "numerical_checks") {
            if (r.contains("side_W")) {
                for (const char* side : {"xmin", "xmax", "ymin", "ymax"})
                    result["side_status"][side] =
                        numerical_gate(side, r.at("side_W").at(side), true)["status"];
            }
            result["accepted"] = false;
            result["status"] =
                r.value("mandatory_evidence", std::string("UNVERIFIED")) == "CONFLICT"
                    ? "CONFLICT"
                    : "UNVERIFIED";
            result["provenance"] = Json::array({"external method locks required"});
            result["publication_blockers"] =
                Json::array({"mandatory evidence not independently verified"});
        } else if (op == "verify_method")
            throw CodecError({"UNSUPPORTED",
                              "A1",
                              "/binding/method",
                              "externally verified method lock required"});
        else if (op == "validate_block_header") {
            block_size(BlockHeader{
                r.at("dataset"), r.at("dtype"), r.at("shape").get<std::vector<std::size_t>>(), 0});
        } else if (op == "stream_roundtrip")
            result = stream_sort(r.at("source").get<std::string>(),
                                 r.at("destination").get<std::string>(),
                                 r.at("merge_run_records"));
        else
            throw CodecError(
                {"UNSUPPORTED",
                 "A1",
                 "/binding/method",
                 "package codec and complete production method streams are not implemented"});
        result["ok"] = true;
        return result;
    } catch (const CodecError& e) {
        return rejection(e.diagnostic);
    } catch (const std::exception& e) {
        return rejection({"INPUT_INVALID", "json", "/", e.what()});
    }
}
