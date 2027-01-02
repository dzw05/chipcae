#include "../internal/result_source.hpp"

#include <fstream>
#include <iterator>
#include <set>
namespace chipcae::screen_compare::internal {
namespace {
Value file_json(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f)
        fail("INPUT_INVALID", "", "input file unavailable");
    return parse(std::string(std::istreambuf_iterator<char>(f), {}));
}
Value contract_vectors(const Value& req) {
    std::ifstream f(req.at("case_file").as<std::string>(), std::ios::binary);
    std::string raw(std::istreambuf_iterator<char>(f), {});
    auto c = parse(raw);
    auto vectors = file_json(req.at("vector_file").as<std::string>());
    auto physics = c;
    physics.erase("metrics");
    for (auto& d : physics["dies"].array_range())
        d.erase("display_name");
    auto preview = vectors.at("preview_snapshot");
    auto selection = preview.at("selection");
    auto command = vectors.at("submit_without_case");
    auto changed = preview;
    changed["selection"]["settings"]["pc"] = "GMG-z-B";
    auto changed_hash = typed_digest("preview", changed);
    auto changed_command = command;
    changed_command["preview_sha256"] = changed_hash;
    return object({{"trailing_LF", !raw.empty() && raw.back() == '\n'},
                   {"source_hash", digest(raw)},
                   {"input_hash", typed_digest("input", object({{"case", c}, {"files", array()}}))},
                   {"physics_hash", typed_digest("physics", physics)},
                   {"selection_mesh_sig", typed_digest("selection-mesh", selection)},
                   {"preview_sha256", typed_digest("preview", preview)},
                   {"command_hash", typed_digest("command", command)},
                   {"changed_preview_sha256", changed_hash},
                   {"changed_command_hash", typed_digest("command", changed_command)}});
}
} // namespace
Value run_request(const Value& req) {
    const auto op = req.at("op").as<std::string>();
    if (op == "compare") {
        Json snapshot(Value(jsoncons::json_const_pointer_arg, &req.at("source")));
        SyntheticSource source(snapshot, req.get_value_or<std::string>("workspace", "."));
        return store_comparison(Value(jsoncons::json_const_pointer_arg, &req),
                                source,
                                req.get_value_or<std::string>("output_dir", "comparison"))
            .value;
    }
    if (op == "scenario") {
        Value steps = array();
        for (auto step : req.at("steps").array_range()) {
            step["workspace"] = req.get_value_or<std::string>("workspace", ".");
            step["output_dir"] = req.get_value_or<std::string>("output_dir", "comparison");
            steps.push_back(run_request(step));
        }
        return object({{"steps", steps}});
    }
    if (op == "canonical_bytes") {
        auto c = canonical_bytes(parse(req.at("raw").as<std::string>()));
        return object({{"canonical", c}, {"sha256", digest(c)}});
    }
    if (op == "read_comparison" || op == "codec_roundtrip") {
        auto c = read_comparison(req.at("raw").as<std::string>());
        auto p = c;
        p.erase("assessment_hash");
        return object({{"comparison", c},
                       {"canonical", canonical_bytes(p)},
                       {"assessment_hash", c["assessment_hash"]}});
    }
    if (op == "audit_reuse")
        return audit_reuse(req);
    if (op == "affected_descendants") {
        std::set<std::string> reached = {req.at("invalid").as<std::string>()};
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto& e : req.at("edges").array_range())
                if ((e.at("action") == "reuse" || e.at("action") == "derive") &&
                    e.contains("evidence_ref") && e.at("evidence_ref").is_string() &&
                    !e.at("evidence_ref").as<std::string>().empty() &&
                    reached.contains(e.at("source").as<std::string>()))
                    changed = reached.insert(e.at("target").as<std::string>()).second || changed;
        }
        reached.erase(req.at("invalid").as<std::string>());
        return object({{"affected", reached}});
    }
    if (op == "check_evidence") {
        auto metric = req.at("metric").as<std::string>();
        number(req.at("value"), "/value");
        double v = std::abs(req.at("value").as<double>());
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
        return object({{"predicate_satisfied", passed},
                       {"capability", "UNVERIFIED"},
                       {"verdict", passed ? "UNVERIFIED" : "FAIL"}});
    }
    if (op == "layer_verdicts") {
        Value out = Value{};
        const auto& evidence = req.at("evidence");
        for (auto k : {"mapping", "discretization", "equivalence"}) {
            const auto& item = evidence.at_or_null(k);
            bool violated = item.is_object() && item.at_or_null("status") == "FAIL";
            out[k] = object({{"status", violated ? "FAIL" : "UNVERIFIED"},
                             {"source", std::string("evidence/") + k},
                             {"reason",
                              violated ? "recorded violation"
                                       : "mandatory independently signed evidence absent"}});
        }
        return out;
    }
    if (op == "validate_result") {
        validate_result(parse(req.at("raw").as<std::string>()));
        return object({{"valid", true}});
    }
    if (op == "validate_source") {
        for (auto k : {"objects", "files"})
            if (req.contains(k))
                unique(req[k],
                       std::string_view(k) == "objects" ? "object_id" : "name",
                       "/" + std::string(k));
        return object({{"valid", true}});
    }
    if (op == "validate_case") {
        auto v = parse(req.at("raw").as<std::string>());
        if (!v.is_object() || v.get_value_or<std::string>("schema", "") != "chipcae.screen-case/1")
            fail("INPUT_INVALID", "", "production case schema required; index helper prohibited");
        return object({{"valid", true}});
    }
    if (op == "index_adapter_test_only") {
        const auto& a = req.at("input");
        auto nx = a.at("nx").as<int>(), ny = a.at("ny").as<int>(), nz = a.at("nz").as<int>();
        Value rows = array();
        if (nx <= 0 || ny <= 0 || nz <= 0 || nx > 100 || ny > 100 || nz > 100)
            fail("INPUT_INVALID", "/input", "invalid helper dimensions");
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i)
                for (int k = 0; k < nz; ++k)
                    rows.push_back(object({{"i", i},
                                           {"j", j},
                                           {"k", k},
                                           {"原型下标", (i * ny + j) * nz + k},
                                           {"v3下标", (j * nx + i) * nz + k}}));
        return object({{"mappings", rows}});
    }
    if (op == "contract_vectors")
        return contract_vectors(req);
    fail("UNSUPPORTED", "/op", "unknown offline operation");
}
namespace {
void require_comparison_steps(const Value& req) {
    const auto op = req.at("op").as<std::string>();
    if (op == "compare")
        return;
    if (op == "scenario") {
        for (const auto& step : req.at("steps").array_range())
            require_comparison_steps(step);
        return;
    }
    fail("UNSUPPORTED", "/op", "production entry requires comparison operation");
}
} // namespace
Value run_request(const Value& req, const ResultSource& source) {
    // Validate the entire operation tree before resolving or persisting any step.
    require_comparison_steps(req);
    const auto op = req.at("op").as<std::string>();
    if (op == "scenario") {
        Value steps = array();
        for (auto step : req.at("steps").array_range()) {
            step["workspace"] = req.get_value_or<std::string>("workspace", ".");
            step["output_dir"] = req.get_value_or<std::string>("output_dir", "comparison");
            steps.push_back(run_request(step, source));
        }
        return object({{"steps", steps}});
    }
    if (op == "compare") {
        for (auto side : {"left", "right"}) {
            if (!req.contains(side))
                fail("RESULT_UNAVAILABLE", "/" + std::string(side), "comparison side missing");
            text(req.at(side), "/" + std::string(side));
        }
        // Validate the resolved production identities before comparing or writing.
        // No request-contained adapter is consulted, including on failure.
        for (auto side : {"left", "right"}) {
            const auto path = "/" + std::string(side);
            if (!req.contains(side))
                fail("RESULT_UNAVAILABLE", path, "comparison side missing");
            text(req.at(side), path);
            auto result = source.resolve(req.at(side).as<std::string>(), side);
            for (auto key :
                 {"result_id", "design_id", "native_mesh_sig", "method", "read_method"}) {
                if (!result.value.contains(key))
                    fail("INPUT_INVALID", path + "/" + key, "published identity missing");
                text(result.value.at(key), path + "/" + key);
            }
            if (result.value.at("result_id") != req.at(side))
                fail("INTEGRITY_FAILED", path + "/result_id", "source identity mismatch");
            validate_result(result.value);
            const auto& snapshot = source.snapshot().value;
            const auto id = req.at(side).as<std::string>();
            if (!snapshot.contains("results") || !snapshot.at("results").contains(id))
                fail("RESULT_UNAVAILABLE", path, "published binding missing");
            const auto& entry = snapshot.at("results").at(id);
            if (!entry.contains("binding"))
                fail("INPUT_INVALID", path + "/binding", "published binding missing");
            for (auto key :
                 {"result_id", "design_id", "native_mesh_sig", "method", "read_method"}) {
                if (!entry.at("binding").contains(key) ||
                    entry.at("binding").at(key) != result.value.at(key))
                    fail("INTEGRITY_FAILED", path + "/" + key, "published binding mismatch");
            }
        }
        return store_comparison(Value(jsoncons::json_const_pointer_arg, &req),
                                source,
                                req.get_value_or<std::string>("output_dir", "comparison"))
            .value;
    }
    fail("UNSUPPORTED", "/op", "production entry requires comparison operation");
}
Value dispatch(std::string_view raw, const std::function<void(std::string_view)>& stage) {
    Value out;
    try {
        auto request = parse(raw);
        if (stage)
            stage("parse");
        out = run_request(request);
    } catch (const Diagnostic& e) {
        out = object({{"diagnostics",
                       array({object({{"code", e.code},
                                      {"pointer", e.pointer},
                                      {"object", e.pointer.empty() ? "request" : e.pointer},
                                      {"reason", e.what()}})})}});
    } catch (const std::exception& e) {
        out = object({{"diagnostics",
                       array({object({{"code", "INPUT_INVALID"},
                                      {"pointer", ""},
                                      {"object", "request"},
                                      {"reason", e.what()}})})}});
    }
    out["observations"] = object({{"solver_calls", 0}, {"result_id_allocations", 0}});
    return out;
}
std::string acceptance_request(std::string_view raw) {
    return canonical_bytes(dispatch(raw, {}));
}
} // namespace chipcae::screen_compare::internal
