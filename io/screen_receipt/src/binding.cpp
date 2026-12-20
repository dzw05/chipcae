#include "package.hpp"
namespace chipcae::io::screen_receipt {
namespace {
bool text(const Json& j) {
    return j.is_string() && !j.get_ref<const std::string&>().empty();
}
bool hash(const Json& j) {
    if (!text(j))
        return false;
    auto& s = j.get_ref<const std::string&>();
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
    for (auto& entry : originals) {
        if (entry.at("method") == method && entry.at("capability_version") == capability) {
            if (found)
                missing();
            found = &entry;
        }
    }
    if (!found || !found->contains("solver_sha256") || !found->contains("verification_sha256"))
        missing();
    auto& raw = found->at("bytes").get_ref<const std::string&>();
    auto digest = byte_hash(raw);
    require(found->at("solver_sha256") == digest && found->at("verification_sha256") == digest,
            "external method digests");
    auto doc = parse_json(raw);
    keys(doc, {"schema", "capability_version", "code_commit", "checks"});
    if (doc.at("schema") != "screen-checks/1" || doc.at("capability_version") != capability ||
        !doc.at("checks").is_array() || doc.at("checks").empty())
        missing();
    std::array<std::string, 3> prior{};
    for (auto& row : doc.at("checks")) {
        std::array<std::string, 3> key{row.at("check_id"), row.at("scope"), row.at("component")};
        if (key <= prior || row.at("method") != method || row.at("threshold").is_null() ||
            row.at("boundary_vectors").empty())
            missing();
        prior = key;
    }
    return {{"checker_lock_sha256", digest}, {"checks", doc.at("checks")}, {"eligible", false}};
}
void validate_binding(const Json& b, const Json& context, const Json& version) {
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
    for (auto& [key, v] : b.items()) {
        if (key.ends_with("_sha256") || key.ends_with("_hash") || key.ends_with("_sig"))
            require(hash(v), key);
        else if (key == "pid" || key == "attempt_no" || key == "native_calls")
            require(v.is_number_integer() && v.get<I>() > 0, key);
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
        return;
    }
    auto lock = verify_method(
        b.at("method"), b.at("capability_version"), context.value("external_locks", Json::array()));
    require(lock.at("checker_lock_sha256") == b.at("checker_lock_sha256"), "method lock digest");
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
    require(version == src.at("solver_version"), "solver identity");
    for (auto key : {"case", "intent", "request", "start", "synced"})
        require(byte_hash(src.at(key).get_ref<const std::string&>()) ==
                    b.at(std::string(key) + "_sha256").get<std::string>(),
                "original byte digest");
    auto intent = parse_json(src.at("intent").get<std::string>()),
         start = parse_json(src.at("start").get<std::string>()),
         synced = parse_json(src.at("synced").get<std::string>()),
         request = parse_json(src.at("request").get<std::string>());
    require(intent.at("event") == "call_intent" && start.at("event") == "native_solve_started" &&
                start.at("solver_version") == version,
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
    require(request.at("preview_snapshot") == context.at("preview_snapshot") &&
                request.at("budget") == context.at("submit_without_case").at("budget"),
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
}
} // namespace chipcae::io::screen_receipt
