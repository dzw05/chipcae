#include "ledger.hpp"

#include "canonical.hpp"
#include "chipcae/jobmgr/local_paths.hpp"
#include "evidence.hpp"

#include <limits>
#include <set>
namespace chipcae::screen {
namespace {
std::uint64_t integer(const Json& j, const char* key) {
    if (!j.contains(key) || !j.at(key).is_number())
        throw Rejection("INPUT_INVALID",
                        "task",
                        "",
                        std::string("/budget/") + key,
                        "safe nonnegative integer required");
    const auto v = j.at(key).as<double>();
    if (v < 0 || v > 9007199254740991.0 || std::floor(v) != v)
        throw Rejection("INPUT_INVALID",
                        "task",
                        "",
                        std::string("/budget/") + key,
                        "safe nonnegative integer required");
    return static_cast<std::uint64_t>(v);
}
std::string request_key(const Json& c) {
    Json key = Json::array();
    key.push_back(c.at("project_id"));
    key.push_back(c.at("request_id"));
    return canonical(key);
}
std::string design_key(const Json& c) {
    Json key = Json::array();
    for (const auto* k : {"project_id", "task_id", "design_id"})
        key.push_back(c.at(k));
    return canonical(key);
}
void validate_case(const Json& cmd) {
    const auto& c = cmd.at("case");
    if (!c.is_object() || text(c, "schema") != "chipcae.screen-case/1")
        throw Rejection(
            "UNSUPPORTED", "case", "", "/case/schema", "supported chipcae.screen-case/1");
    canonical_case(c);
    for (const auto* k : {"footprint_um", "materials", "layers", "dies", "boundary", "metrics"})
        if (!c.contains(k))
            throw Rejection(
                "INPUT_INVALID", "case", "", "/case/" + std::string(k), "required case key");
    if (!c.at("dies").is_array() || c.at("dies").empty())
        throw Rejection("INPUT_INVALID", "case", "", "/case/dies", "nonempty die list required");
    double power = 0;
    for (const auto& d : c.at("dies").array_range()) {
        const auto& rect = d.at("rect_um");
        const auto p = d.at("power_W").as<double>();
        if (!std::isfinite(p) || p < 0 || rect.size() != 4 ||
            rect[2].as<double>() <= rect[0].as<double>() ||
            rect[3].as<double>() <= rect[1].as<double>())
            throw Rejection("INPUT_INVALID",
                            "die",
                            text(d, "die_id"),
                            "/case/dies",
                            "invalid power or positive volume");
        power += p;
    }
    if (!std::isfinite(power) || power <= 0)
        throw Rejection(
            "INPUT_INVALID", "case", "", "/case/dies", "positive package power required");
    for (const auto& l : c.at("layers").array_range())
        if (l.at("thickness_um").as<double>() <= 0)
            throw Rejection("INPUT_INVALID",
                            "layer",
                            text(l, "layer_id"),
                            "/case/layers",
                            "positive thickness required");
    for (const auto& m : c.at("materials").array_range()) {
        const auto& k = m.at("k_W_mK");
        if (k.is_number()) {
            if (!(k.as<double>() > 0))
                throw Rejection("INPUT_INVALID",
                                "material",
                                text(m, "material_id"),
                                "/case/materials",
                                "positive conductivity required");
        } else if (text(k, "kind") != "diag3")
            throw Rejection("UNSUPPORTED",
                            "material",
                            text(m, "material_id"),
                            "/case/materials",
                            "unsupported tensor");
        else if (!c.contains("material_evidence"))
            throw Rejection("INPUT_INVALID",
                            "material",
                            text(m, "material_id"),
                            "/case/material_evidence",
                            "tensor requires complete evidence");
    }
}
} // namespace
Ledger::Ledger(std::filesystem::path root, Adapters adapters, FaultHook fault)
    : store_(std::move(root), std::move(fault)), adapters_(std::move(adapters)),
      state_(store_.reopen()) {
    if (!state_.empty())
        return;
    state_ = Json::object();
    for (const auto* k : {"sequence",
                          "attempt_no",
                          "reserved",
                          "spent",
                          "reserved_cells",
                          "spent_cells",
                          "spent_total",
                          "debit_transactions",
                          "published",
                          "stop_requests",
                          "dispatches",
                          "real_entries",
                          "result_readbacks",
                          "queued",
                          "created_result_ids",
                          "created_assessment_ids",
                          "legacy_fallbacks"})
        state_[k] = 0;
    for (const auto* k : {"queryable",
                          "eligible",
                          "publication_barrier",
                          "previous_active",
                          "screen_sources_pass",
                          "busy"})
        state_[k] = false;
    state_["result_id"] = Json::null();
    state_["call_state"] = "NOT_CALLED";
    state_["generation"] = "";
    state_["requests"] = Json::object();
    state_["designs"] = Json::object();
    state_["previews"] = Json::object();
    state_["executable_capabilities"] = Json::array();
}
void Ledger::commit(Json next, std::string_view boundary) {
    if (blocked_)
        throw std::runtime_error("writer blocked after persistence failure");
    next["sequence"] = state_.at("sequence").as<std::uint64_t>() + 1;
    try {
        store_.commit(next, boundary);
        state_ = std::move(next);
    } catch (...) {
        blocked_ = true;
        throw;
    }
}
Json Ledger::observe() const {
    std::lock_guard guard(mutex_);
    return state_;
}
Json Ledger::handle(std::string_view raw) {
    std::lock_guard guard(mutex_);
    Json c = Json::object();
    try {
        c = parse_strict(raw);
        validate_envelope(c);
        return command(c);
    } catch (const Rejection& e) {
        return reject(c, e);
    } catch (const std::exception& e) {
        return reject(
            c,
            Rejection("PERSISTENCE_FAILED",
                      "attempt",
                      state_.contains("attempt") ? text(state_["attempt"], "attempt_id") : "",
                      "/binding/attempt_id",
                      e.what()));
    }
}
Json Ledger::capability(const Json& c) const {
    if (!adapters_.capability)
        throw Rejection("UNSUPPORTED",
                        "envelope",
                        text(c, "request_id"),
                        "/method",
                        "no independently verified dual-signed method capability");
    auto cap = adapters_.capability(c);
    if (cap.empty() || text(cap, "method") != text(c, "method") || !cap.contains("limits") ||
        text(cap, "checker_lock_sha256").empty())
        throw Rejection("UNSUPPORTED",
                        "envelope",
                        text(c, "request_id"),
                        "/method",
                        "trusted method lookup unavailable");
    if (c.contains("checker_lock_sha256") &&
        c.at("checker_lock_sha256") != cap.at("checker_lock_sha256"))
        throw Rejection("INTEGRITY_FAILED",
                        "file",
                        "checker-lock",
                        "/checker_lock_sha256",
                        "selected lock differs from trusted original");
    return cap;
}
Json Ledger::attempt_reply(const Json& c) const {
    const auto& a = state_.at("attempt");
    auto r = envelope(c, text(a, "status"));
    for (const auto* k : {"attempt_id", "attempt_no", "generation", "run_id"})
        r[k] = a.at(k);
    if (!state_.at("result_id").is_null())
        r["result_id"] = state_.at("result_id");
    return r;
}
Json Ledger::command(const Json& c) {
    const auto op = text(c, "op"), key = request_key(c), binding = canonical(c);
    const bool write = op == "submit" || op == "preview" || op == "cancel";
    const auto& requests = state_.at("requests");
    if (requests.contains(key)) {
        const auto& old = requests.at(key);
        if (text(old, "command") != binding)
            throw Rejection("REQUEST_CONFLICT",
                            "request",
                            text(c, "request_id"),
                            "/request_id",
                            "request already bound to another complete command");
        if (op == "submit" && text(old.at("reply"), "status") == "accepted" &&
            state_.contains("attempt") &&
            text(state_["attempt"], "request_id") == text(c, "request_id"))
            return attempt_reply(c);
        return old.at("reply");
    }
    if (op == "status") {
        if (!state_.contains("attempt") ||
            text(c, "attempt_id") != text(state_["attempt"], "attempt_id") ||
            text(c, "generation") != text(state_["attempt"], "generation"))
            throw Rejection("RESULT_UNAVAILABLE",
                            "attempt",
                            text(c, "attempt_id"),
                            "/attempt_id",
                            "unknown attempt binding");
        return attempt_reply(c);
    }
    if (op == "reopen") {
        auto r = envelope(c, "completed");
        r["eligible"] = false;
        return r;
    }
    if (op == "read") {
        if (c.contains("field") && text(c.at("field"), "generation") != text(state_, "generation"))
            throw Rejection("STALE_FIELD",
                            "result",
                            text(c, "result_id"),
                            "/field/generation",
                            "generation no longer active");
        throw Rejection("RESULT_UNAVAILABLE",
                        "result",
                        text(c, "result_id"),
                        "/result_id",
                        "no verified published result");
    }
    if (op == "capabilities") {
        auto r = envelope(c, "completed");
        r["capability"] = capability(c);
        r["checker_lock_sha256"] = r["capability"]["checker_lock_sha256"];
        return r;
    }
    Json reply;
    try {
        if ((op == "preview" || op == "submit") && state_.at("busy").as<bool>())
            throw Rejection(
                "BUSY", "task", text(c, "task_id"), "/op", "single writer resource occupied");
        if (op == "preview")
            reply = preview(c);
        else if (op == "submit")
            reply = accept(c);
        else if (op == "cancel") {
            if (!state_.contains("attempt") ||
                text(c, "attempt_id") != text(state_["attempt"], "attempt_id") ||
                text(c, "generation") != text(state_["attempt"], "generation"))
                throw Rejection("RESULT_UNAVAILABLE",
                                "attempt",
                                text(c, "attempt_id"),
                                "/attempt_id",
                                "unknown target");
            if (text(state_["attempt"], "status") == "completed")
                reply = attempt_reply(c);
            else {
                if (!state_.at("publication_barrier").as<bool>()) {
                    auto next = state_;
                    next["publication_barrier"] = true;
                    next["attempt"]["status"] = "cancelling";
                    next["stop_requests"] = next["stop_requests"].as<std::uint64_t>() + 1;
                    commit(next, "cancellation-barrier");
                    if (adapters_.terminate)
                        adapters_.terminate(state_.at("attempt"));
                }
                reply = attempt_reply(c);
            }
        } else
            throw Rejection("RESULT_UNAVAILABLE",
                            "result",
                            text(c, "result_id"),
                            "/result_id",
                            "published data unavailable");
    } catch (const Rejection& e) {
        reply = reject(c, e);
    }
    if (write) {
        auto next = state_;
        Json record = Json::object();
        record["command"] = binding;
        record["reply"] = reply;
        next["requests"][key] = record;
        commit(next, "request-decision");
    }
    return reply;
}
Json Ledger::preview(const Json& c) {
    validate_case(c);
    const auto cap = capability(c);
    if (!adapters_.plan)
        throw Rejection("UNSUPPORTED",
                        "task",
                        text(c, "task_id"),
                        "/method",
                        "no deterministic method planner");
    auto snapshot = adapters_.plan(c);
    auto r = envelope(c, "previewed");
    r["preview_snapshot"] = snapshot;
    r["preview_sha256"] = digest("preview", snapshot);
    auto next = state_;
    next["previews"][r["preview_sha256"].as<std::string>()] = snapshot;
    commit(next, "sealed-copy");
    return r;
}
Json Ledger::accept(const Json& c) {
    // A syntactically complete formal version revokes old selection before fallible checks.
    auto next = state_;
    next["previous_active"] = false;
    commit(next, "request-decision");
    validate_case(c);
    const auto cap = capability(c);
    const auto task = text(c, "task_id");
    auto budget_error = [&](const char* field) {
        throw Rejection("BUDGET_EXCEEDED",
                        "task",
                        task,
                        std::string("/budget/") + field,
                        "planned usage exceeds remaining intersected limits");
    };
    const auto& budget = c.at("budget");
    const auto solves = integer(budget, "heat_solves"), cells = integer(budget, "mesh_cells"),
               cumulative = integer(budget, "total_heat_cells");
    if (solves == 0)
        budget_error("heat_solves");
    if (!adapters_.plan)
        throw Rejection("UNSUPPORTED", "task", task, "/method", "planner absent");
    const auto snapshot = adapters_.plan(c);
    const auto planned = integer(snapshot, "planned_cells");
    const auto limit = integer(cap.at("limits"), "mesh_cells");
    if (planned == 0 || planned > cells || planned > cumulative || planned > limit)
        budget_error("mesh_cells");
    const auto dk = design_key(c);
    if (state_["designs"].contains(dk))
        budget_error("heat_solves");
    const auto preview_hash = digest("preview", snapshot);
    if (text(c, "preview_sha256") != preview_hash)
        throw Rejection("INTEGRITY_FAILED",
                        "file",
                        "preview",
                        "/preview_sha256",
                        "preview context differs from sealed plan");
    if (!adapters_.launch)
        throw Rejection("UNSUPPORTED", "task", task, "/method", "execution adapter unavailable");
    Json a = c;
    a.erase("case");
    const auto n = state_.at("attempt_no").as<std::uint64_t>() + 1;
    a["attempt_no"] = n;
    a["attempt_id"] = "A" + std::to_string(n);
    a["generation"] = "G" + std::to_string(n);
    a["run_id"] = jobmgr::make_run_id();
    a["process_instance"] = jobmgr::make_run_id();
    a["status"] = "accepted";
    Json cmd = c;
    cmd.erase("case");
    a["command_hash"] = digest("command", cmd);
    next = state_;
    next["attempt"] = a;
    next["attempt_no"] = n;
    next["generation"] = a["generation"];
    next["busy"] = true;
    next["reserved"] = 1;
    next["spent"] = Json::null();
    next["reserved_cells"] = planned;
    next["spent_cells"] = Json::null();
    next["call_state"] = "CALL_UNKNOWN";
    next["designs"][dk] = a["attempt_id"];
    next["publication_barrier"] = false;
    next["result_id"] = Json::null();
    next["queryable"] = false;
    // The accepted request, reservation and attempt allocation have one visibility boundary.
    auto reply = envelope(c, "accepted");
    for (const auto* k : {"attempt_id", "attempt_no", "generation", "run_id"})
        reply[k] = a[k];
    Json record = Json::object();
    record["command"] = canonical(c);
    record["reply"] = reply;
    next["requests"][request_key(c)] = record;
    commit(next, "reservation");
    const auto intent = canonical(a);
    const auto intent_hash = jobmgr::sha256_hex(intent);
    store_.install("objects/" + a["run_id"].as<std::string>() + "-intent.json", intent, "intent");
    next = state_;
    next["attempt"]["intent_sha256"] = intent_hash;
    commit(next, "intent");
    const auto pid = adapters_.launch(state_.at("attempt"));
    next = state_;
    next["attempt"]["pid"] = pid;
    next["dispatches"] = next["dispatches"].as<std::uint64_t>() + 1;
    commit(next, "handoff");
    return reply;
}
Json Ledger::poll(const Json& e) {
    std::lock_guard guard(mutex_);
    if (!state_.contains("attempt"))
        return Json::object();
    try {
        auto next = state_;
        const auto verified = adapters_.verify_start
                                  ? adapters_.verify_start(state_.at("attempt"), e)
                                  : Json::object();
        if (matching_start(state_.at("attempt"), verified) &&
            state_.at("call_state").as<std::string>() != "CALLED") {
            const auto cells = state_.at("reserved_cells");
            next["reserved"] = 0;
            next["spent"] = 1;
            next["reserved_cells"] = 0;
            next["spent_cells"] = cells;
            next["call_state"] = "CALLED";
            next["spent_total"] = next["spent_total"].as<std::uint64_t>() + 1;
            next["debit_transactions"] = next["debit_transactions"].as<std::uint64_t>() + 1;
            commit(next, "consumption");
        }
        if (e.contains("exited") && e.at("exited").as<bool>()) {
            next = state_;
            next["attempt"]["status"] = "failed";
            // Unknown calls keep the resource path blocked; recovery cannot redispatch.
            if (text(state_, "call_state") == "CALLED" && e.contains("tree_clean") &&
                e.at("tree_clean").as<bool>() && e.contains("lock_released") &&
                e.at("lock_released").as<bool>())
                next["busy"] = false;
            commit(next, "exit");
        }
        return state_;
    } catch (const std::exception& ex) {
        return reject(state_.at("attempt"),
                      Rejection("PERSISTENCE_FAILED",
                                "attempt",
                                text(state_["attempt"], "attempt_id"),
                                "/binding/attempt_id",
                                ex.what()));
    }
}
} // namespace chipcae::screen
