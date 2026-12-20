#include "../internal/result_source.hpp"

#include <fstream>
#include <iterator>
#include <set>
namespace chipcae::screen_compare::internal {
namespace {
Json file_json(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f)
        fail("INPUT_INVALID", "", "input file unavailable");
    return parse(std::string(std::istreambuf_iterator<char>(f), {}));
}
Json contract_vectors(const Json& req) {
    std::ifstream f(req.at("case_file").get<std::string>(), std::ios::binary);
    std::string raw(std::istreambuf_iterator<char>(f), {});
    auto c = parse(raw);
    auto vectors = file_json(req.at("vector_file").get<std::string>());
    auto physics = c;
    physics.erase("metrics");
    for (auto& d : physics["dies"])
        d.erase("display_name");
    auto preview = vectors.at("preview_snapshot");
    auto selection = preview.at("selection");
    auto command = vectors.at("submit_without_case");
    auto changed = preview;
    changed["selection"]["settings"]["pc"] = "GMG-z-B";
    auto changed_hash = typed_digest("preview", changed);
    auto changed_command = command;
    changed_command["preview_sha256"] = changed_hash;
    return {{"trailing_LF", !raw.empty() && raw.back() == '\n'},
            {"source_hash", digest(raw)},
            {"input_hash", typed_digest("input", {{"case", c}, {"files", Json::array()}})},
            {"physics_hash", typed_digest("physics", physics)},
            {"selection_mesh_sig", typed_digest("selection-mesh", selection)},
            {"preview_sha256", typed_digest("preview", preview)},
            {"command_hash", typed_digest("command", command)},
            {"changed_preview_sha256", changed_hash},
            {"changed_command_hash", typed_digest("command", changed_command)}};
}
} // namespace
Json run_request(const Json& req) {
    const auto op = req.at("op").get<std::string>();
    if (op == "compare") {
        SyntheticSource source(req.at("source"), req.value("workspace", "."));
        return store_comparison(req, source, req.value("output_dir", "comparison"));
    }
    if (op == "scenario") {
        Json steps = Json::array();
        for (auto step : req.at("steps")) {
            step["workspace"] = req.value("workspace", ".");
            step["output_dir"] = req.value("output_dir", "comparison");
            steps.push_back(run_request(step));
        }
        return {{"steps", steps}};
    }
    if (op == "canonical_bytes") {
        auto c = canonical_bytes(parse(req.at("raw").get<std::string>()));
        return {{"canonical", c}, {"sha256", digest(c)}};
    }
    if (op == "read_comparison" || op == "codec_roundtrip") {
        auto c = read_comparison(req.at("raw").get<std::string>());
        auto p = c;
        p.erase("assessment_hash");
        return {{"comparison", c},
                {"canonical", canonical_bytes(p)},
                {"assessment_hash", c["assessment_hash"]}};
    }
    if (op == "audit_reuse")
        return audit_reuse(req);
    if (op == "affected_descendants") {
        std::set<std::string> reached = {req.at("invalid").get<std::string>()};
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto& e : req.at("edges"))
                if (e.at("action") != "rebuild" && e.contains("evidence_ref") &&
                    !e.at("evidence_ref").get<std::string>().empty() &&
                    reached.contains(e.at("source").get<std::string>()))
                    changed = reached.insert(e.at("target").get<std::string>()).second || changed;
        }
        reached.erase(req.at("invalid").get<std::string>());
        return {{"affected", reached}};
    }
    if (op == "check_evidence") {
        auto metric = req.at("metric").get<std::string>();
        number(req.at("value"), "/value");
        double v = std::abs(req.at("value").get<double>());
        bool passed;
        if (metric == "residual")
            passed = v <= 3e-10;
        else if (metric == "cell_balance_W")
            passed = v < 1e-8;
        else if (metric == "global_balance_W" || metric == "adiabatic_side_0_W" ||
                 metric == "adiabatic_side_1_W" || metric == "adiabatic_side_2_W" ||
                 metric == "adiabatic_side_3_W")
            passed = v < 1e-9;
        else
            fail("INPUT_INVALID", "/metric", "unknown evidence predicate");
        return {{"predicate_satisfied", passed},
                {"capability", "UNVERIFIED"},
                {"verdict", passed ? "UNVERIFIED" : "FAIL"}};
    }
    if (op == "layer_verdicts") {
        Json out = Json::object();
        for (auto k : {"mapping", "discretization", "equivalence"})
            out[k] = {{"status", "UNVERIFIED"},
                      {"source", std::string("evidence/") + k},
                      {"reason", "mandatory independently signed evidence absent"}};
        return out;
    }
    if (op == "validate_result") {
        validate_result(parse(req.at("raw").get<std::string>()));
        return {{"valid", true}};
    }
    if (op == "validate_source") {
        for (auto k : {"objects", "files"})
            if (req.contains(k))
                unique(req[k],
                       std::string_view(k) == "objects" ? "object_id" : "name",
                       "/" + std::string(k));
        return {{"valid", true}};
    }
    if (op == "validate_case") {
        auto v = parse(req.at("raw").get<std::string>());
        if (!v.is_object() || v.value("schema", "") != "chipcae.screen-case/1")
            fail("INPUT_INVALID", "", "production case schema required; index helper prohibited");
        return {{"valid", true}};
    }
    if (op == "index_adapter_test_only") {
        const auto& a = req.at("input");
        auto nx = a.at("nx").get<int>(), ny = a.at("ny").get<int>(), nz = a.at("nz").get<int>();
        Json rows = Json::array();
        if (nx <= 0 || ny <= 0 || nz <= 0 || nx > 100 || ny > 100 || nz > 100)
            fail("INPUT_INVALID", "/input", "invalid helper dimensions");
        for (int i = 0; i < nx; ++i)
            for (int j = 0; j < ny; ++j)
                for (int k = 0; k < nz; ++k)
                    rows.push_back({{"i", i},
                                    {"j", j},
                                    {"k", k},
                                    {"原型下标", (i * ny + j) * nz + k},
                                    {"v3下标", (j * nx + i) * nz + k}});
        return {{"mappings", rows}};
    }
    if (op == "contract_vectors")
        return contract_vectors(req);
    fail("UNSUPPORTED", "/op", "unknown offline operation");
}
std::string acceptance_request(std::string_view raw) {
    Json out;
    try {
        out = run_request(parse(raw));
    } catch (const Diagnostic& e) {
        out = {{"diagnostics",
                Json::array({{{"code", e.code},
                              {"pointer", e.pointer},
                              {"object", e.pointer.empty() ? "request" : e.pointer},
                              {"reason", e.what()}}})}};
    } catch (const std::exception& e) {
        out = {{"diagnostics",
                Json::array({{{"code", "INPUT_INVALID"},
                              {"pointer", ""},
                              {"object", "request"},
                              {"reason", e.what()}}})}};
    }
    out["observations"] = {{"solver_calls", 0}, {"result_id_allocations", 0}};
    return out.dump(-1, ' ', false, Json::error_handler_t::strict);
}
} // namespace chipcae::screen_compare::internal
