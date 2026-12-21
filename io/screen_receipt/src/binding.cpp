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
    std::array<std::string, 3> prior{};
    for (auto& row : doc.at("checks").array_range()) {
        std::array<std::string, 3> key{row.at("check_id").as<std::string>(),
                                       row.at("scope").as<std::string>(),
                                       row.at("component").as<std::string>()};
        if (key <= prior || row.at("method") != method || row.at("threshold").is_null() ||
            row.at("boundary_vectors").empty())
            missing();
        prior = key;
    }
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
