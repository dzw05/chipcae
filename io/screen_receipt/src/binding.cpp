#include "package.hpp"
namespace chipcae::io::screen_receipt {
namespace {
bool text(const Json& j) {
    return j.is_string() && !j.as_string_view().empty();
}
bool hash(const Json& j) {
    if (!text(j))
        return false;
    auto s = j.as_string_view();
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == s.npos;
}
void match(const Json& source, const Json& actual, std::initializer_list<const char*> names) {
    for (auto name : names)
        require(source.at(name) == actual.at(name), std::string("original differs: ") + name);
}
} // namespace
void validate_case(const Json& input) {
    auto invalid = [](std::string field, std::string why) {
        throw CodecError({"INPUT_INVALID", "case", std::move(field), std::move(why)});
    };
    auto positive = [](const Json& x) {
        return x.is_number() && std::isfinite(x.as<double>()) && x.as<double>() > 0;
    };
    if (!input.contains("schema"))
        invalid("/schema", "missing version");
    if (input.at("schema") != "chipcae.screen-case/1")
        throw CodecError({"UNSUPPORTED", "case", "/schema", "expected chipcae.screen-case/1"});
    auto allowed = std::set<std::string>{"schema",
                                         "footprint_um",
                                         "materials",
                                         "layers",
                                         "dies",
                                         "boundary",
                                         "metrics",
                                         "material_blocks",
                                         "material_evidence"};
    for (auto& m : input.object_range())
        if (!allowed.contains(m.key()))
            invalid("/" + m.key(), "unknown case field");
    auto& footprint = input.at("footprint_um");
    if (!footprint.is_array() || footprint.size() != 2)
        invalid("/footprint_um", "footprint shape");
    for (auto& x : footprint.array_range())
        if (!x.is_int64() || x.as<I>() <= 0)
            invalid("/footprint_um", "invalid extent");
    auto& bc = input.at("boundary");
    for (auto name : {"ambient_C", "bottom_C", "stress_free_C"})
        if (!bc.contains(name) || bc.at(name).is_null())
            throw CodecError({"REFERENCE_MISSING",
                              "case",
                              std::string("/boundary/") + name,
                              "missing temperature reference"});
        else if (!bc.at(name).is_number() || !(bc.at(name).as<double>() > -273.15))
            invalid(std::string("/boundary/") + name, "invalid absolute temperature");
    keys(bc, {"ambient_C", "bottom_C", "stress_free_C", "top_W_m2K", "sides", "contact"});
    if (!positive(bc.at("top_W_m2K")) || bc.at("bottom_C") != bc.at("ambient_C") ||
        bc.at("sides") != "adiabatic" || bc.at("contact") != "none")
        invalid("/boundary", "invalid thermal boundary");
    std::set<std::string> ids, layers, metrics;
    bool evidence = false;
    for (auto& m : input.at("materials").array_range()) {
        if (!text(m.at("material_id")) || !ids.insert(m.at("material_id").as<std::string>()).second)
            invalid("/materials", "invalid material id");
        if (m.contains("tensor")) {
            evidence = true;
            keys(m, {"material_id", "tensor"});
            auto& tensor = m.at("tensor");
            keys(tensor, {"kind", "values_W_mK"});
            auto& k = tensor.at("kind");
            if (k != "scalar" && k != "diag3")
                throw CodecError({"UNSUPPORTED", "case", "/materials", "unsupported tensor kind"});
            auto& values = tensor.at("values_W_mK");
            if (!values.is_array() || values.size() != (k == "scalar" ? 1u : 3u))
                invalid("/materials", "invalid tensor size");
            for (auto& x : values.array_range())
                if (!positive(x))
                    invalid("/materials", "invalid tensor value");
        } else {
            keys(m, {"material_id", "k_W_mK"});
            if (!positive(m.at("k_W_mK")))
                invalid("/materials", "invalid conductivity");
        }
    }
    for (auto& layer : input.at("layers").array_range()) {
        keys(layer, {"layer_id", "material_id", "thickness_um"});
        if (!text(layer.at("layer_id")) ||
            !layers.insert(layer.at("layer_id").as<std::string>()).second ||
            !text(layer.at("material_id")) ||
            !ids.contains(layer.at("material_id").as<std::string>()) ||
            !positive(layer.at("thickness_um")))
            invalid("/layers", "invalid layer or material");
    }
    auto region = [&](const Json& item) {
        if (!text(item.at("material_id")) ||
            !ids.contains(item.at("material_id").as<std::string>()) || !text(item.at("layer_id")) ||
            !layers.contains(item.at("layer_id").as<std::string>()))
            invalid("/layers", "unknown region owner");
    };
    auto rect = [&](const Json& item) {
        auto& r = item.at("rect_um");
        if (!r.is_array() || r.size() != 4)
            invalid("/rect_um", "invalid rectangle");
        for (auto& x : r.array_range())
            if (!x.is_int64())
                invalid("/rect_um", "integer coordinates required");
        for (int d = 0; d < 2; ++d)
            if (r.at(d) < 0 || r.at(d) >= r.at(d + 2) || r.at(d + 2) > footprint.at(d))
                invalid("/rect_um", "invalid rectangle extent");
    };
    if (input.contains("material_blocks")) {
        I prior = 0;
        for (auto& b : input.at("material_blocks").array_range()) {
            evidence = true;
            keys(b, {"block_id", "layer_id", "rect_um", "material_id"});
            if (!b.at("block_id").is_int64() || b.at("block_id").as<I>() <= prior)
                invalid("/material_blocks", "invalid block order");
            prior = b.at("block_id").as<I>();
            region(b);
            rect(b);
        }
    }
    if (evidence && !input.contains("material_evidence"))
        invalid("/material_evidence", "missing material evidence");
    if (input.contains("material_evidence")) {
        auto& e = input.at("material_evidence");
        keys(e, {"layout", "equivalent", "projection", "recovery", "applicability", "risks"});
        if (!text(e.at("applicability")) || !e.at("risks").is_array() ||
            (e.at("layout").is_null() && e.at("risks").empty()))
            invalid("/material_evidence", "missing applicability or risks");
        for (auto& risk : e.at("risks").array_range())
            if (!text(risk))
                invalid("/material_evidence/risks", "invalid risk");
        for (auto key : {"layout", "equivalent", "projection", "recovery"}) {
            auto& v = e.at(key);
            if (std::string_view(key) == "layout" && v.is_null())
                continue;
            keys(v, {"version", "source", "sha256", "depends_on"});
            if (!text(v.at("version")) || !text(v.at("source")) || !hash(v.at("sha256")))
                invalid("/material_evidence", "invalid provenance");
            for (auto& dep : v.at("depends_on").array_range())
                if (!hash(dep))
                    invalid("/material_evidence", "invalid dependency");
        }
    }
    std::size_t spots = 0;
    if (input.at("dies").empty() || input.at("dies").size() > 16)
        invalid("/dies", "die count");
    for (auto& d : input.at("dies").array_range()) {
        keys(d,
             {"die_id", "display_name", "layer_id", "material_id", "rect_um", "power_W", "spots"});
        region(d);
        rect(d);
        if (!text(d.at("die_id")) || !text(d.at("display_name")) || !d.at("power_W").is_number() ||
            d.at("power_W") < 0)
            invalid("/dies", "die identity or power");
        for (auto& s : d.at("spots").array_range()) {
            keys(s, {"spot_id", "rect_um", "power_W"});
            rect(s);
            if (++spots > 24 || !text(s.at("spot_id")) || !positive(s.at("power_W")))
                invalid("/dies", "invalid active spot");
        }
    }
    for (auto& metric : input.at("metrics").array_range()) {
        if (metric != "die_peak" && metric != "hotspot" && metric != "ranking")
            throw CodecError({"UNSUPPORTED", "case", "/metrics", "unknown metric"});
        if (!metrics.insert(metric.as<std::string>()).second)
            invalid("/metrics", "duplicate metric");
    }
    if (metrics.empty())
        invalid("/metrics", "empty metrics");
}
Json verify_method(const std::string& method,
                   const std::string& capability,
                   const Json& originals) {
    auto missing = []() {
        throw CodecError({"UNSUPPORTED",
                          "A1",
                          "/binding/method",
                          "unique externally signed method lock required"});
    };
    if ((method != "cc_struct_tpfa/1" && method != "fvm_hmm_face/1") || !originals.is_array())
        missing();
    const Json* found = nullptr;
    for (auto& entry : originals.array_range()) {
        if (entry.at("method") == method && entry.at("capability_version") == capability) {
            if (found)
                missing();
            found = &entry;
        }
    }
    if (!found || !found->contains("solver_sha256") || !found->contains("verification_sha256"))
        missing();
    auto raw = found->at("bytes").as_string_view();
    auto digest = byte_hash(raw);
    require(found->at("solver_sha256") == digest && found->at("verification_sha256") == digest,
            "external method digests");
    auto doc = parse_json(raw);
    keys(doc, {"schema", "capability_version", "code_commit", "checks"});
    if (doc.at("schema") != "screen-checks/1" || doc.at("capability_version") != capability ||
        !doc.at("checks").is_array() || doc.at("checks").empty())
        missing();
    const std::string_view commit = method == "cc_struct_tpfa/1"
                                        ? "32c09f2b7d41744d7aa95f3cb7c1c9607604b196"
                                        : "b816c3afccc27b9d5f6a6377c361361d16cbc122";
    if (doc.at("code_commit") != std::string(commit) || capability == "UNVERIFIED" ||
        capability.empty())
        missing();
    std::set<std::string> mandatory{
        "original_relative", "max_cell_abs", "global_abs", "native_convergence"};
    std::set<std::string> sides{"xmin", "xmax", "ymin", "ymax"};
    std::array<std::string, 3> prior{};
    for (auto& row : doc.at("checks").array_range()) {
        for (auto name : {"method",
                          "checker_version",
                          "source_version",
                          "file_sha256",
                          "symbol",
                          "lines",
                          "check_id",
                          "scope",
                          "component",
                          "quantity",
                          "unit",
                          "precision",
                          "reduction",
                          "formula",
                          "operator",
                          "threshold",
                          "zero_rule"})
            if (!row.contains(name) || !text(row.at(name)) || row.at(name) == "UNVERIFIED" ||
                row.at(name) == "CONFLICT")
                missing();
        if (!hash(row.at("file_sha256")) || !row.contains("boundary_vectors") ||
            !row.at("boundary_vectors").is_array() ||
            (row.contains("status") && row.at("status") != "VERIFIED"))
            missing();
        std::array<std::string, 3> key{row.at("check_id").as<std::string>(),
                                       row.at("scope").as<std::string>(),
                                       row.at("component").as<std::string>()};
        if (key <= prior || row.at("method") != method || row.at("threshold").is_null() ||
            row.at("boundary_vectors").empty())
            missing();
        mandatory.erase(key[0]);
        if (key[0] == "adiabatic_abs")
            sides.erase(key[2]);
        prior = key;
    }
    if (!mandatory.empty() || !sides.empty())
        missing();
    return Json{
        jsoncons::json_object_arg,
        {{"checker_lock_sha256", digest}, {"checks", doc.at("checks")}, {"eligible", false}}};
}
Json validate_binding(const Json& b, const Json& context, const Json& version) {
    keys(b,
         {"attempt_id",
          "generation",
          "process_instance",
          "input_hash",
          "model_id",
          "model_hash",
          "native_version",
          "selection_mesh_sig",
          "native_mesh_sig",
          "preview_sha256",
          "method",
          "capability_version",
          "checker_lock_sha256",
          "schema",
          "project_id",
          "task_id",
          "design_id",
          "request_id",
          "attempt_no",
          "run_id",
          "command_hash",
          "source_hash",
          "physics_hash",
          "request_sha256",
          "case_sha256",
          "intent_sha256",
          "start_sha256",
          "synced_sha256",
          "pid",
          "native_calls"});
    for (const auto& member : b.object_range()) {
        const auto& key = member.key();
        const auto& v = member.value();
        if (key.ends_with("_sha256") || key.ends_with("_hash") || key.ends_with("_sig"))
            require(hash(v), key);
        else if (key == "pid" || key == "attempt_no" || key == "native_calls")
            require(v.is_int64() && v.as<I>() > 0, key);
        else
            require(text(v), key);
    }
    require(b.at("native_calls") == 1 && b.at("schema") == "screen/1", "attempt schema or calls");
    keys(version, {"kernel", "commit", "exe_sha256", "method_version"});
    require(text(version.at("kernel")) && text(version.at("commit")) &&
                hash(version.at("exe_sha256")) && version.at("method_version") == "1",
            "solver provenance");
    if (b.at("native_version") == "synthetic-functional-only") {
        require(version.at("kernel") == b.at("native_version"),
                "functional evidence identification");
    } else {
        auto lock = verify_method(
            b.at("method").as<std::string>(),
            b.at("capability_version").as<std::string>(),
            context.get_value_or<Json>("external_locks", Json(jsoncons::json_array_arg)));
        require(lock.at("checker_lock_sha256") == b.at("checker_lock_sha256"),
                "method lock digest");
    }
    auto& src = context.at("origin");
    match(src,
          b,
          {"attempt_id",
           "attempt_no",
           "generation",
           "run_id",
           "process_instance",
           "pid",
           "model_id",
           "native_version",
           "native_calls"});
    require(same_value(version, src.at("solver_version")), "solver identity");
    for (auto key : {"case", "intent", "request", "start", "synced"})
        require(byte_hash(src.at(key).as_string_view()) ==
                    b.at(std::string(key) + "_sha256").as<std::string>(),
                "original byte digest");
    auto intent = parse_json(src.at("intent").as<std::string>()),
         start = parse_json(src.at("start").as<std::string>()),
         synced = parse_json(src.at("synced").as<std::string>()),
         request = parse_json(src.at("request").as<std::string>());
    require(intent.at("event") == "call_intent" && start.at("event") == "native_solve_started" &&
                same_value(start.at("solver_version"), version),
            "missing native evidence");
    keys(intent,
         {"schema",
          "project_id",
          "task_id",
          "design_id",
          "request_id",
          "attempt_id",
          "attempt_no",
          "generation",
          "run_id",
          "input_hash",
          "command_hash",
          "event",
          "time_utc"});
    keys(start,
         {"schema",
          "project_id",
          "task_id",
          "design_id",
          "request_id",
          "attempt_id",
          "attempt_no",
          "generation",
          "run_id",
          "input_hash",
          "command_hash",
          "event",
          "time_utc",
          "pid",
          "process_instance",
          "solver_version",
          "intent_sha256"});
    require(text(intent.at("time_utc")) && text(start.at("time_utc")), "missing event timestamp");
    keys(request.at("binding"),
         {"schema",
          "project_id",
          "task_id",
          "design_id",
          "request_id",
          "attempt_id",
          "attempt_no",
          "generation",
          "run_id",
          "input_hash",
          "command_hash",
          "source_hash",
          "physics_hash"});
    keys(synced, {"schema", "attempt_id", "generation", "pid", "process_instance", "start_sha256"});
    match(b,
          synced,
          {"schema", "attempt_id", "generation", "pid", "process_instance", "start_sha256"});
    match(b, start, {"pid", "process_instance", "intent_sha256"});
    match(b,
          request,
          {"case_sha256",
           "intent_sha256",
           "process_instance",
           "capability_version",
           "checker_lock_sha256",
           "preview_sha256"});
    require(same_value(request.at("preview_snapshot"), context.at("preview_snapshot")) &&
                same_value(request.at("budget"), context.at("submit_without_case").at("budget")),
            "request snapshot");
    for (const Json* j :
         std::initializer_list<const Json*>{&intent, &start, &request.at("binding")})
        match(b,
              *j,
              {"schema",
               "project_id",
               "task_id",
               "design_id",
               "request_id",
               "attempt_id",
               "attempt_no",
               "generation",
               "run_id",
               "input_hash",
               "command_hash"});
    match(b, request.at("binding"), {"source_hash", "physics_hash"});
    keys(request,
         {"binding",
          "case_sha256",
          "intent_sha256",
          "budget",
          "capability_version",
          "checker_lock_sha256",
          "preview_snapshot",
          "preview_sha256",
          "requirements",
          "probes",
          "process_instance"});
    auto& requirements = request.at("requirements");
    keys(requirements, {"method", "method_version", "selection_constraints", "metrics"});
    const auto& selection = context.at("preview_snapshot").at("selection");
    for (auto name : {"method", "method_version", "selection_constraints"})
        require(same_value(requirements.at(name), selection.at(name)),
                "execute method or constraints");
    require(same_value(requirements.at("metrics"),
                       parse_json(src.at("case").as_string_view()).at("metrics")),
            "execute metrics");
    auto& actual = request.at("probes");
    const Json empty(jsoncons::json_array_arg);
    auto requested = merge_probes(context.at("submit_without_case").at("probes"), empty);
    auto merged = merge_probes(actual, empty);
    std::map<std::string, std::set<std::string>> origins;
    for (const auto& p : merged.at("probes").array_range())
        for (const auto& origin : p.at("origins").array_range())
            origins[canonical(p.at("key"))].insert(origin.as<std::string>());
    for (const auto& p : requested.at("probes").array_range())
        for (const auto& origin : p.at("origins").array_range())
            require(origins[canonical(p.at("key"))].contains(origin.as<std::string>()),
                    "execute dropped requested probe");
    return actual;
}
} // namespace chipcae::io::screen_receipt
