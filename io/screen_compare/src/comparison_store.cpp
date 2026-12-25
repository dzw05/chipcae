#include "../internal/result_source.hpp"

#include <chipcae/io/file_sha256.hpp>
#include <fstream>
namespace chipcae::screen_compare::internal {
namespace {
std::string stored_hash(const std::filesystem::path& p) {
    if (std::filesystem::is_symlink(p) || !std::filesystem::is_regular_file(p))
        fail("INTEGRITY_FAILED", "/store", "stored object unavailable");
    auto hash = io::file_sha256(p);
    if (!hash)
        fail("INTEGRITY_FAILED", "/store", "cannot read stored object");
    return hash->hex;
}
template <class T>
void save(const std::filesystem::path& p, const T& payload) {
    std::ofstream f(p, std::ios::binary);
    if constexpr (std::is_same_v<T, Value>)
        emit_canonical(payload, f);
    else
        f << payload;
    f.close();
    if (!f)
        fail("PERSISTENCE_FAILED", "/store", "cannot persist comparison");
}
} // namespace
Json store_comparison(const Json& request,
                      const ResultSource& source,
                      const std::filesystem::path& output) try {
    const auto& req = request.value;
    for (auto key : {"project_id", "comparison_id", "cost_refs", "validation_refs"})
        if (!req.contains(key))
            fail("INPUT_INVALID", "/" + std::string(key), "request field absent");
    text(req.at("project_id"), "/project_id");
    text(req.at("comparison_id"), "/comparison_id");
    Value normalized;
    for (const auto& member : req.object_range()) {
        const auto& k = member.key();
        if (k == "workspace" || k == "output_dir" || k == "op")
            continue;
        if (k == "cost_refs" || k == "validation_refs")
            normalized[k] = member.value();
        else
            normalized[k] = Value(jsoncons::json_const_pointer_arg, &member.value());
    }
    for (auto k : {"cost_refs", "validation_refs"}) {
        auto& a = normalized[k];
        if (!a.is_array())
            fail("INPUT_INVALID", "/" + std::string(k), "array required");
        std::sort(a.array_range().begin(), a.array_range().end());
        a.erase(std::unique(a.array_range().begin(), a.array_range().end()), a.array_range().end());
    }
    const auto bytes = canonical_bytes(normalized);
    const auto project = req.at("project_id").as<std::string>();
    const auto id = req.at("comparison_id").as<std::string>();
    // Preserve original directory names for ordinary identifiers.
    const auto scope =
        digest(project.find('/') != std::string::npos || id.find('/') != std::string::npos
                   ? canonical_bytes(array({project, id}))
                   : project + "/" + id);
    auto dir = output / scope;
    const bool retry = std::filesystem::exists(dir);
    if (retry) {
        if (std::filesystem::is_symlink(dir))
            fail("INTEGRITY_FAILED", "/store", "invalid store directory");
        auto store_hash = stored_hash(dir / "record.json");
        if (stored_hash(dir / "request.json") != digest(bytes))
            return object(
                {{"diagnostics",
                  array({object(
                      {{"code", "REQUEST_CONFLICT"},
                       {"pointer", "/comparison_id"},
                       {"object", req.at("comparison_id")},
                       {"reason",
                        "project request identity already has different normalized content"}})})},
                 {"store_hash", store_hash}});
    }
    // Recheck both raw results and attachments on replay. Require the *entire*
    // stored response to match before returning the original assessment.
    auto response = compare(request, source).value;
    response["evidence_hash"] = digest(canonical_bytes(response.at("evidence")));
    const auto assessment = response.at("assessment_bytes").as_string_view();
    const auto& evidence = response.at("evidence");
    if (retry) {
        const auto hash = stored_hash(dir / "record.json");
        if (hash != digest(canonical_bytes(response)) ||
            stored_hash(dir / "comparison.json") != digest(assessment) ||
            stored_hash(dir / "evidence.json") != response.at("evidence_hash").as_string_view())
            fail("INTEGRITY_FAILED", "/store", "immutable persisted evidence mismatch");
        response["store_hash"] = hash;
        return response;
    }
    std::filesystem::create_directories(output);
    auto staging = output / (scope + ".pending");
    if (!std::filesystem::create_directory(staging))
        fail("REQUEST_CONFLICT", "/comparison_id", "comparison publication already in progress");
    try {
        save(staging / "request.json", bytes);
        save(staging / "comparison.json", assessment);
        save(staging / "evidence.json", evidence);
        save(staging / "record.json", response);
        response["store_hash"] = stored_hash(staging / "record.json");
        std::filesystem::rename(staging, dir);
    } catch (...) {
        std::filesystem::remove_all(staging);
        throw;
    }
    return response;
} catch (const std::filesystem::filesystem_error& e) {
    fail("PERSISTENCE_FAILED", "/store", e.what());
}
} // namespace chipcae::screen_compare::internal
