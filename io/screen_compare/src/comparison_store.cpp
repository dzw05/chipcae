#include "../internal/result_source.hpp"

#include <fstream>
#include <iterator>
namespace chipcae::screen_compare::internal {
namespace {
std::string load(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        fail("INTEGRITY_FAILED", "/store", "stored object unavailable");
    return {std::istreambuf_iterator<char>(f), {}};
}
void save(const std::filesystem::path& p, std::string_view bytes) {
    std::ofstream f(p, std::ios::binary);
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    f.close();
    if (!f)
        fail("INTEGRITY_FAILED", "/store", "cannot persist comparison");
}
} // namespace
Json store_comparison(const Json& req,
                      const ResultSource& source,
                      const std::filesystem::path& output) {
    auto normalized = req;
    for (auto k : {"workspace", "output_dir", "op"})
        normalized.erase(k);
    for (auto k : {"cost_refs", "validation_refs"})
        if (normalized.contains(k)) {
            auto& a = normalized[k];
            std::sort(a.begin(), a.end());
            a.erase(std::unique(a.begin(), a.end()), a.end());
        }
    const auto bytes = canonical_bytes(normalized);
    auto scope = digest(req.at("project_id").get<std::string>() + "/" +
                        req.at("comparison_id").get<std::string>());
    auto dir = output / scope;
    if (std::filesystem::exists(dir)) {
        auto stored = parse(load(dir / "record.json"));
        auto store_hash = digest(canonical_bytes(stored));
        if (load(dir / "request.json") != bytes)
            return {
                {"diagnostics",
                 Json::array(
                     {{{"code", "REQUEST_CONFLICT"},
                       {"pointer", "/comparison_id"},
                       {"object", req.at("comparison_id")},
                       {"reason",
                        "project request identity already has different normalized content"}}})},
                {"store_hash", store_hash}};
        read_comparison(stored.at("assessment_bytes").get<std::string>());
        if (load(dir / "comparison.json") != stored.at("assessment_bytes").get<std::string>() ||
            load(dir / "evidence.json") != canonical_bytes(stored.at("evidence")) ||
            digest(canonical_bytes(stored.at("evidence"))) !=
                stored.at("evidence_hash").get<std::string>())
            fail("INTEGRITY_FAILED", "/store", "immutable persisted evidence mismatch");
        stored["store_hash"] = store_hash;
        return stored;
    }
    // Validate everything before creating output. Directory rename publishes a complete record.
    auto response = compare(req, source);
    response["evidence_hash"] = digest(canonical_bytes(response.at("evidence")));
    std::filesystem::create_directories(output);
    auto staging = output / (scope + ".pending");
    if (!std::filesystem::create_directory(staging))
        fail("REQUEST_CONFLICT", "/comparison_id", "comparison publication already in progress");
    try {
        save(staging / "request.json", bytes);
        save(staging / "comparison.json", response.at("assessment_bytes").get<std::string>());
        save(staging / "evidence.json", canonical_bytes(response.at("evidence")));
        save(staging / "record.json", canonical_bytes(response));
        std::filesystem::rename(staging, dir);
    } catch (...) {
        std::filesystem::remove_all(staging);
        throw;
    }
    response["store_hash"] = digest(canonical_bytes(response));
    return response;
}
} // namespace chipcae::screen_compare::internal
