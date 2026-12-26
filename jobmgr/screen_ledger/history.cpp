#include "history.hpp"

#include <fstream>
#include <iterator>
namespace chipcae::screen {
void History::reopen(const std::filesystem::path& path) {
    const auto file = path / "manifest.json";
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(file)))
        throw std::runtime_error("legacy manifest must be regular");
    std::ifstream in(file, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot open legacy manifest");
    auto value = parse_strict(std::string(std::istreambuf_iterator<char>(in), {}));
    if (text(value, "schema_version") != "chipcae.results/1.0" || text(value, "result_id").empty())
        throw std::runtime_error("unsupported legacy manifest");
    manifest_ = std::move(value);
}
Json History::list() const {
    Json r = Json::object();
    r["native_ids"] = Json::array();
    if (manifest_.contains("result_id"))
        r["native_ids"].push_back(manifest_.at("result_id"));
    return r;
}
Json History::summary(std::string_view id) const {
    if (text(manifest_, "result_id") != id)
        throw Rejection(
            "RESULT_UNAVAILABLE", "result", std::string(id), "/result_id", "unknown native result");
    Json r = Json::object();
    r["values"] = manifest_;
    r["missing"] = Json::object();
    for (const auto* k : {"model_hash",
                          "selection_mesh_sig",
                          "native_mesh_sig",
                          "reuse",
                          "checker_version",
                          "verification_version",
                          "checker_lock_sha256",
                          "call_state",
                          "start",
                          "confirmation",
                          "method",
                          "material_signature"}) {
        if (manifest_.contains(k))
            continue;
        r["values"][k] = Json::null();
        Json item = Json::object();
        item["field"] = k;
        item["source"] = "manifest.json";
        item["reason"] = "absent from native legacy record";
        r["missing"][k] = item;
    }
    return r;
}
} // namespace chipcae::screen
