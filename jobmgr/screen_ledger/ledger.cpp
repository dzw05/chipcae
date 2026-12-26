#include "ledger.hpp"

#include "canonical.hpp"
#include "chipcae/jobmgr/local_paths.hpp"
#include "evidence.hpp"
#include "process_identity.hpp"
#include "publication.hpp"

#include <chrono>
#include <ctime>
#include <fcntl.h>
#include <limits>
#include <set>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
namespace chipcae::screen {
namespace {
std::string utc_now() {
    const auto value = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    struct tm utc{};
    if (!gmtime_r(&value, &utc))
        throw std::runtime_error("UTC clock conversion failed");
    char text[32];
    if (std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%SZ", &utc) == 0)
        throw std::runtime_error("UTC clock formatting failed");
    return text;
}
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
void validate_case(const Json& cmd) try {
    const auto& c = cmd.at("case");
    if (!c.is_object() || text(c, "schema") != "chipcae.screen-case/1")
        throw Rejection(
            "UNSUPPORTED", "case", "", "/case/schema", "supported chipcae.screen-case/1");
    const std::set<std::string> keys{"schema",
                                     "footprint_um",
                                     "materials",
                                     "layers",
                                     "dies",
                                     "boundary",
                                     "metrics",
                                     "material_blocks",
                                     "material_evidence"};
    for (const auto& field : c.object_range())
        if (!keys.contains(std::string(field.key())))
            throw Rejection("INPUT_INVALID",
                            "case",
                            "",
                            "/case/" + std::string(field.key()),
                            "unknown case key");
    canonical_case(c);
    for (const auto* k : {"footprint_um", "materials", "layers", "dies", "boundary", "metrics"})
        if (!c.contains(k))
            throw Rejection(
                "INPUT_INVALID", "case", "", "/case/" + std::string(k), "required case key");
    if (!c.at("dies").is_array() || c.at("dies").empty())
        throw Rejection("INPUT_INVALID", "case", "", "/case/dies", "nonempty die list required");
    if (!c.at("boundary").is_object())
        throw Rejection("INPUT_INVALID", "case", "", "/case/boundary", "boundary object required");
    for (const auto* k : {"ambient_C", "bottom_C", "stress_free_C"})
        if (!c.at("boundary").contains(k) || !c.at("boundary").at(k).is_number())
            throw Rejection("REFERENCE_MISSING",
                            "model",
                            "",
                            "/case/boundary/" + std::string(k),
                            "explicit temperature reference required");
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
} catch (const Rejection&) {
    throw;
} catch (const std::exception& e) {
    throw Rejection("INPUT_INVALID", "case", "", "/case", e.what());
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
    state_["attempts"] = Json::object();
    state_["results"] = Json::object();
    state_["accounts"] = Json::object();
    state_["assessments"] = Json::object();
    state_["assessment_no"] = 0;
    state_["executable_capabilities"] = Json::array();
}
Ledger::~Ledger() {
    for (auto& worker : start_workers_)
        shutdown(worker.first, SHUT_RDWR);
    for (auto& worker : start_workers_) {
        worker.second.join();
        close(worker.first);
    }
}
void Ledger::serve_start(int fd, const std::string& attempt) {
    char request = 0;
    iovec io{&request, 1};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(ucred))]{};
    msghdr message{};
    message.msg_iov = &io;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    if (recvmsg(fd, &message, 0) != 1)
        return;
    char reply = 'N';
    try {
        auto* header = CMSG_FIRSTHDR(&message);
        if (!header || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_CREDENTIALS ||
            header->cmsg_len != CMSG_LEN(sizeof(ucred)))
            throw std::runtime_error("missing credentials");
        const auto pid = reinterpret_cast<const ucred*>(CMSG_DATA(header))->pid;
        // A callback can wait for its child while handle owns mutex_. Reject rather than deadlock.
        std::unique_lock guard(mutex_, std::try_to_lock);
        if (!guard || request != 'S' || blocked_ || !state_.contains("attempt"))
            throw std::runtime_error("start not ready");
        const auto& a = state_.at("attempt");
        const auto identity = process_identity(pid);
        if (text(a, "attempt_id") != attempt || !a.contains("pid") ||
            a.at("pid").as<long>() != pid || text(a, "pid_starttime") != identity.starttime ||
            text(a, "pid_boot_id") != identity.boot_id ||
            (a.contains("start_authorized") && a.at("start_authorized").as<bool>()))
            throw std::runtime_error("start instance mismatch or duplicate");
        auto next = state_;
        next["attempt"]["start_authorized"] = true;
        commit(next, "start-authorized");
        reply = 'Y';
    } catch (const std::exception&) {
    }
    send(fd, &reply, 1, MSG_NOSIGNAL);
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
    auto r = state_;
    if (adapters_.observations) {
        const auto observed = adapters_.observations(state_);
        for (const auto& p : observed.object_range())
            r[p.key()] = p.value();
    }
    return r;
}
void Ledger::archive(Json& next) const {
    if (next.contains("attempt"))
        next["attempts"][text(next["attempt"], "attempt_id")] = next["attempt"];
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
    const auto method = text(c, "method");
    if (method != "cc_struct_tpfa/1" && method != "fvm_hmm_face/1")
        throw Rejection(
            "UNSUPPORTED", "envelope", text(c, "request_id"), "/method", "unsupported method");
    auto cap = adapters_.capability(c);
    bool complete = !cap.empty() && text(cap, "method") == method &&
                    text(cap, "method_version") == "1" &&
                    !text(cap, "capability_version").empty() &&
                    (!c.contains("capability_version") ||
                     cap.at("capability_version") == c.at("capability_version"));
    for (const auto* key : {"solver_version",
                            "methods",
                            "physics",
                            "units",
                            "limits",
                            "metrics",
                            "fields",
                            "reuse",
                            "checker_lock_sha256",
                            "checks"})
        complete = complete && cap.contains(key);
    if (!complete || !cap.at("methods").is_array() || !cap.at("limits").is_object() ||
        text(cap, "checker_lock_sha256").size() != 64)
        throw Rejection("UNSUPPORTED",
                        "envelope",
                        text(c, "request_id"),
                        "/method",
                        "complete trusted method capability unavailable");
    std::string last;
    bool selected = false;
    for (const auto& row : cap.at("methods").array_range()) {
        const auto name = text(row, "method");
        if (name.empty() || (!last.empty() && name <= last) || text(row, "method_version") != "1")
            throw Rejection("UNSUPPORTED",
                            "envelope",
                            text(c, "request_id"),
                            "/method",
                            "ambiguous trusted methods index");
        last = name;
        auto query = c;
        query["method"] = name;
        const auto original = adapters_.capability(query);
        if (text(original, "method") != name ||
            text(original, "capability_version") != text(cap, "capability_version") ||
            text(original, "checker_lock_sha256") != text(row, "checker_lock_sha256"))
            throw Rejection("INTEGRITY_FAILED",
                            "file",
                            "checker-lock",
                            "/checker_lock_sha256",
                            "method row differs from its independent original");
        if (name == method) {
            selected = row.contains("limits") && row.at("limits") == cap.at("limits") &&
                       text(row, "checker_lock_sha256") == text(cap, "checker_lock_sha256");
        }
    }
    if (!selected)
        throw Rejection("INTEGRITY_FAILED",
                        "file",
                        "checker-lock",
                        "/checker_lock_sha256",
                        "selected capability does not match method row");
    if (c.contains("checker_lock_sha256") &&
        c.at("checker_lock_sha256") != cap.at("checker_lock_sha256"))
        throw Rejection("INTEGRITY_FAILED",
                        "file",
                        "checker-lock",
                        "/checker_lock_sha256",
                        "selected lock differs from trusted original");
    return cap;
}
Json Ledger::attempt_reply(const Json& c, const Json& a) const {
    auto r = envelope(c, text(a, "status"));
    for (const auto* k : {"attempt_id", "attempt_no", "generation", "run_id"})
        r[k] = a.at(k);
    if (a.contains("result_id"))
        r["result_id"] = a.at("result_id");
    return r;
}
Json Ledger::command(const Json& c) {
    const auto op = text(c, "op"), key = request_key(c), binding = canonical(canonical_command(c));
    const bool write = op == "submit" || op == "preview" || op == "cancel" || op == "evaluate";
    const auto& requests = state_.at("requests");
    if (requests.contains(key)) {
        const auto& old = requests.at(key);
        if (text(old, "command") != binding)
            throw Rejection("REQUEST_CONFLICT",
                            "request",
                            text(c, "request_id"),
                            "/request_id",
                            "request already bound to another complete command");
        if ((op == "submit" || op == "cancel") && old.at("reply").contains("attempt_id")) {
            const auto id = text(old.at("reply"), "attempt_id");
            if (state_.contains("attempt") && text(state_["attempt"], "attempt_id") == id) {
                if (state_["attempt"].contains("result_id"))
                    read_result(state_["attempt"]);
                return attempt_reply(c, state_["attempt"]);
            }
            if (state_["attempts"].contains(id)) {
                if (state_["attempts"][id].contains("result_id"))
                    read_result(state_["attempts"][id]);
                return attempt_reply(c, state_["attempts"][id]);
            }
        }
        return old.at("reply");
    }
    if (op == "status") {
        if (!state_.contains("attempt") ||
            text(c, "attempt_id") != text(state_["attempt"], "attempt_id") ||
            text(c, "generation") != text(state_["attempt"], "generation") ||
            text(c, "project_id") != text(state_["attempt"], "project_id") ||
            text(c, "task_id") != text(state_["attempt"], "task_id"))
            throw Rejection("RESULT_UNAVAILABLE",
                            "attempt",
                            text(c, "attempt_id"),
                            "/attempt_id",
                            "unknown attempt binding");
        const auto reply = attempt_reply(c, state_["attempt"]);
        auto next = state_;
        Json record = Json::object();
        record["command"] = binding;
        record["reply"] = reply;
        next["requests"][key] = record;
        commit(next, "request-decision");
        return reply;
    }
    if (op == "reopen") {
        auto r = envelope(c, "completed");
        r["eligible"] = false;
        return r;
    }
    if (op == "read")
        return read_result(c);
    if (op == "capabilities") {
        auto r = envelope(c, "completed");
        const auto cap = capability(c);
        for (const auto& value : cap.object_range())
            r[value.key()] = value.value();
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
        else if (op == "evaluate")
            reply = evaluate(c);
        else if (op == "cancel") {
            if (!state_.contains("attempt") ||
                text(c, "attempt_id") != text(state_["attempt"], "attempt_id") ||
                text(c, "generation") != text(state_["attempt"], "generation") ||
                text(c, "project_id") != text(state_["attempt"], "project_id") ||
                text(c, "task_id") != text(state_["attempt"], "task_id"))
                throw Rejection("RESULT_UNAVAILABLE",
                                "attempt",
                                text(c, "attempt_id"),
                                "/attempt_id",
                                "unknown target");
            if (text(state_["attempt"], "status") == "completed")
                reply = attempt_reply(c, state_["attempt"]);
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
                reply = attempt_reply(c, state_["attempt"]);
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
void Ledger::validate_input(const Json& c) const {
    if (!adapters_.validate)
        throw Rejection("UNSUPPORTED",
                        "case",
                        "",
                        "/case",
                        "screen-power/1 validation integration unavailable");
    const auto checked = adapters_.validate(c);
    if (text(checked, "schema") != "screen-power/1" ||
        text(checked, "checker_lock_sha256") != text(c, "checker_lock_sha256"))
        throw Rejection("INTEGRITY_FAILED",
                        "file",
                        "power-validation",
                        "/checker_lock_sha256",
                        "input validator binding differs");
    if (!checked.contains("ok") || !checked.at("ok").is_bool() || !checked.at("ok").as<bool>()) {
        if (checked.contains("errors") && checked.at("errors").is_array() &&
            !checked.at("errors").empty()) {
            const auto& error = checked.at("errors")[0];
            validate_error_code(text(error, "code"));
            throw Rejection(text(error, "code"),
                            text(error.at("affected_object"), "type"),
                            text(error.at("affected_object"), "id"),
                            text(error, "field"),
                            text(error, "reason"));
        }
        throw Rejection("VERIFICATION_FAILED",
                        "case",
                        "",
                        "/case",
                        "input validator did not provide mandatory findings");
    }
    if (!checked.contains("case") ||
        canonical_case(checked.at("case")) != canonical_case(c.at("case")))
        throw Rejection(
            "INTEGRITY_FAILED", "case", "", "/case", "validate operation changed submitted case");
    const auto actual = submission_identity(c);
    for (const auto* k : {"input_hash", "physics_hash"})
        if (actual.at(k) != c.at(k))
            throw Rejection("INTEGRITY_FAILED",
                            "case",
                            "",
                            "/" + std::string(k),
                            "case differs from submitted identity");
    if (!adapters_.source)
        throw Rejection("UNSUPPORTED",
                        "file",
                        "source",
                        "/source_hash",
                        "trusted upstream original lookup unavailable");
    const auto source = adapters_.source(c);
    if (text(source, "source_hash") != text(c, "source_hash"))
        throw Rejection("INTEGRITY_FAILED",
                        "file",
                        "source",
                        "/source_hash",
                        "upstream original digest mismatch");
    if (integer(source, "input_bytes") > 1048576 || canonical(c.at("case")).size() > 1048576)
        throw Rejection("BUDGET_EXCEEDED",
                        "task",
                        text(c, "task_id"),
                        "/budget/mesh_cells",
                        "input exceeds 1 MiB");
}
Json Ledger::preview(const Json& c) {
    validate_case(c);
    const auto cap = capability(c);
    validate_input(c);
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
    r["input_hash"] = c.at("input_hash");
    r["physics_hash"] = c.at("physics_hash");
    auto command = c;
    command.erase("case");
    r["command_hash"] = digest("command", command);
    Json definition = Json::object();
    definition["physics_hash"] = c.at("physics_hash");
    definition["selection_mesh_sig"] = digest("selection-mesh", snapshot.at("selection"));
    definition["material_evidence"] = c.at("case").contains("material_evidence")
                                          ? c.at("case").at("material_evidence")
                                          : Json::null();
    const auto material = definition.at("material_evidence");
    if (material.is_object())
        for (const auto& field : material.object_range())
            definition[field.key()] = field.value();
    r["definition"] = definition;
    r["model_hash"] = digest("model", definition);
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
    const auto task = adapters_.original_task ? adapters_.original_task(c) : text(c, "task_id");
    auto original = c;
    original["task_id"] = task;
    const auto dk = design_key(original);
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
    if (solves == 0 || state_["designs"].contains(dk))
        budget_error("heat_solves");
    validate_input(c);
    if (!adapters_.plan)
        throw Rejection("UNSUPPORTED", "task", task, "/method", "planner absent");
    const auto reference = text(c, "preview_sha256");
    const auto snapshot = state_["previews"].contains(reference) ? state_["previews"].at(reference)
                          : adapters_.preview_lookup             ? adapters_.preview_lookup(c)
                                                                 : Json::object();
    auto context = c;
    for (const auto* k : {"op", "request_id", "case", "preview_sha256"})
        context.erase(k);
    if (snapshot.empty() || !snapshot.contains("context") || context != snapshot.at("context") ||
        digest("preview", snapshot) != reference)
        throw Rejection("INTEGRITY_FAILED",
                        "file",
                        "preview",
                        "/preview_sha256",
                        "sealed preview absent or context differs");
    const auto planned = integer(snapshot, "planned_cells");
    const auto limit = integer(cap.at("limits"), "mesh_cells");
    if (planned == 0 || planned > cells || planned > cumulative || planned > limit)
        budget_error("mesh_cells");
    const auto limits = adapters_.limits ? adapters_.limits(c) : Json::object();
    auto within = [&](const char* key, std::uint64_t usage) {
        return !limits.contains(key) || usage <= integer(limits, key);
    };
    if (limits.contains("registered_versions") && integer(limits, "registered_versions") > 32)
        budget_error("mesh_cells");
    if (limits.contains("planned_shape")) {
        std::uint64_t count = 1;
        for (const auto& dimension : limits.at("planned_shape").array_range()) {
            const auto size = dimension.as<std::uint64_t>();
            if (size == 0 || size > 9007199254740991ULL / count)
                budget_error("mesh_cells");
            count *= size;
        }
        if (count > cells)
            budget_error("mesh_cells");
    }
    if (!within("heat_solves", 1))
        budget_error("heat_solves");
    if (!within("mesh_cells", planned) || !within("total_heat_cells", planned))
        budget_error("mesh_cells");
    const auto account_key = canonical(Json::array({c.at("project_id"), Json(task)}));
    auto account =
        state_["accounts"].contains(account_key) ? state_["accounts"][account_key] : Json::object();
    const auto used = account.contains("cells") ? integer(account, "cells") : 0;
    const auto versions = account.contains("versions") ? integer(account, "versions") : 0;
    if (!account.contains("versions_seen"))
        account["versions_seen"] = Json::object();
    const auto design = text(c, "design_id");
    const bool new_version = !account["versions_seen"].contains(design);
    const auto ceiling = account.contains("ceiling")
                             ? std::min(cumulative, integer(account, "ceiling"))
                             : cumulative;
    if (versions + static_cast<unsigned>(new_version) > 32 ||
        !within("versions", versions + static_cast<unsigned>(new_version)) || used > ceiling ||
        planned > ceiling - used)
        budget_error("mesh_cells");
    // The design key was checked above under the same single-writer lock.
    // An unseen A-provided task/design is admitted here without prior registration.
    const auto preview_hash = digest("preview", snapshot);
    if (text(c, "preview_sha256") != preview_hash)
        throw Rejection("INTEGRITY_FAILED",
                        "file",
                        "preview",
                        "/preview_sha256",
                        "preview context differs from sealed plan");
    if (!adapters_.launch && !(adapters_.launch_verified || adapters_.launch_start))
        throw Rejection("UNSUPPORTED", "task", task, "/method", "execution adapter unavailable");
    Json a = c;
    a["snapshot"] = snapshot;
    a["case_definition"] = c.at("case");
    a["die_ids"] = Json::array();
    const auto accepted_case = canonical_case(c.at("case"));
    for (const auto& die : accepted_case.at("dies").array_range())
        a["die_ids"].push_back(die.at("die_id"));
    a.erase("case");
    const auto n = state_.at("attempt_no").as<std::uint64_t>() + 1;
    a["attempt_no"] = n;
    a["attempt_id"] = "A" + std::to_string(n);
    a["generation"] = "G" + std::to_string(n);
    a["run_id"] = jobmgr::make_run_id();
    a["process_instance"] = jobmgr::make_run_id();
    a["status"] = "accepted";
    Json cmd = canonical_command(c);
    cmd.erase("case");
    a["command_hash"] = digest("command", cmd);
    next = state_;
    if (next.contains("attempt") && next["attempt"].contains("start_authorized") &&
        next["attempt"]["start_authorized"].as<bool>())
        throw Rejection("BUSY",
                        "attempt",
                        text(next["attempt"], "attempt_id"),
                        "/op",
                        "durable start permission prevents replacement");
    archive(next);
    // I25: stage the first business registration only after every admission gate.
    // The account is shared by project + original task, never by design or request.
    // commit(reservation) publishes it together with the design, attempt and replay record.
    account["cells"] = used + planned;
    account["versions"] = versions + static_cast<unsigned>(new_version);
    account["versions_seen"][design] = true;
    account["ceiling"] = ceiling;
    next["accounts"][account_key] = account;
    a["account_key"] = account_key;
    a["design_key"] = dk;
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
    record["command"] = canonical(canonical_command(c));
    record["reply"] = reply;
    next["requests"][request_key(c)] = record;
    // A per-attempt directory certificate also exercises parent-directory durability
    // before any execution permission can exist.
    store_.install("objects/" + text(a, "run_id") + "/directory.json", "{}", "mkdir-parent-sync");
    commit(next, "reservation");
    if (adapters_.close_dispatch && adapters_.close_dispatch(a)) {
        next = state_;
        next["reserved"] = 0;
        next["spent"] = 0;
        next["reserved_cells"] = 0;
        next["spent_cells"] = 0;
        next["call_state"] = "NOT_CALLED";
        next["attempt"]["status"] = "cancelled";
        next["attempt"]["dispatch_closed"] = true;
        next["busy"] = false;
        next["publication_barrier"] = true;
        next["accounts"][account_key]["cells"] = used;
        next["designs"].erase(dk);
        commit(next, "dispatch-closure");
        return attempt_reply(c, state_["attempt"]);
    }
    const auto case_bytes = canonical(c.at("case"));
    store_.install("objects/" + text(a, "run_id") + "/case.json", case_bytes, "input-snapshot");
    Json intent_record = Json::object();
    for (const auto* k : {"schema",
                          "project_id",
                          "task_id",
                          "design_id",
                          "request_id",
                          "attempt_id",
                          "attempt_no",
                          "generation",
                          "run_id",
                          "input_hash",
                          "command_hash"})
        intent_record[k] = a.at(k);
    intent_record["event"] = "call_intent";
    intent_record["time_utc"] = adapters_.utc_now ? adapters_.utc_now() : utc_now();
    const auto intent = canonical(intent_record);
    const auto intent_hash = jobmgr::sha256_hex(intent);
    store_.install("objects/" + text(a, "run_id") + "/intent.json", intent, "intent");
    next = state_;
    if (c.contains("input.native")) {
        const auto native = native_entry_bytes(c);
        const auto native_ref = "objects/" + text(a, "run_id") + "/input.native";
        store_.install(native_ref, native, "native-input");
        next["attempt"]["native_input_ref"] = native_ref;
        next["attempt"]["native_input_sha256"] = jobmgr::sha256_hex(native);
    }
    next["attempt"]["native_input_kind"] =
        c.contains("input.native") ? "input.native" : "canonical_case_json_legacy";
    if (!c.contains("input.native"))
        next["attempt"]["native_input_sha256"] = jobmgr::sha256_hex(case_bytes);
    next["attempt"]["intent_sha256"] = intent_hash;
    next["attempt"]["case_sha256"] = jobmgr::sha256_hex(case_bytes);
    Json execute = envelope(c, "reserved");
    execute.erase("status");
    execute["op"] = "execute";
    execute["binding"] = intent_record;
    execute["binding"].erase("event");
    execute["binding"].erase("time_utc");
    execute["binding"]["source_hash"] = c.at("source_hash");
    execute["binding"]["physics_hash"] = c.at("physics_hash");
    for (const auto* k : {"case_sha256", "intent_sha256", "process_instance"})
        execute[k] = next["attempt"].at(k);
    for (const auto* k :
         {"budget", "capability_version", "checker_lock_sha256", "preview_sha256", "probes"})
        execute[k] = c.at(k);
    execute["preview_snapshot"] = snapshot;
    execute["requirements"] = Json::object();
    execute["requirements"]["method"] = c.at("method");
    execute["requirements"]["method_version"] = snapshot.at("selection").at("method_version");
    execute["requirements"]["selection_constraints"] =
        snapshot.at("selection").at("selection_constraints");
    execute["requirements"]["metrics"] = c.at("case").at("metrics");
    const auto execution_bytes = canonical(execute);
    const auto execution_ref = "objects/" + text(a, "run_id") + "/request.json";
    store_.install(execution_ref, execution_bytes, "execution-request");
    next["attempt"]["request_sha256"] = jobmgr::sha256_hex(execution_bytes);
    next["attempt"]["execution_request"] = execution_ref;
    commit(next, "intent");
    next = state_;
    std::string material;
    if ((adapters_.launch_verified || adapters_.launch_start)) {
        next["attempt"]["start_channel_required"] = static_cast<bool>(adapters_.launch_start);
        Json m = next.at("attempt");
        m["native_input_sha256"] = next["attempt"].at("native_input_sha256");
        if (c.contains("input.native"))
            m["native_entry"] = c.at("input.native");
        else
            m["native_bytes"] = case_bytes;
        m["intent_bytes"] = store_.read("objects/" + text(a, "run_id") + "/intent.json");
        m["request_bytes"] = store_.read(execution_ref);
        if (jobmgr::sha256_hex(text(m, "intent_bytes")) != intent_hash ||
            jobmgr::sha256_hex(text(m, "request_bytes")) != text(m, "request_sha256"))
            throw Rejection(
                "INTEGRITY_FAILED", "file", "handoff", "/handoff", "installed originals differ");
        m["interface_version"] = "verified_submission_v1";
        material = canonical(m);
        next["attempt"]["verified_submission_sha256"] = jobmgr::sha256_hex(material);
    }
    next["attempt"]["handoff_authorized"] = true;
    next["dispatches"] = next["dispatches"].as<std::uint64_t>() + 1;
    commit(next, "handoff");
    long pid;
    if ((adapters_.launch_verified || adapters_.launch_start)) {
#ifdef __linux__
        const int fd = memfd_create("verified_submission_v1", 0);
        const int authority = open(store_.root().c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (fd < 0 || authority < 0) {
            if (fd >= 0)
                close(fd);
            if (authority >= 0)
                close(authority);
            throw std::runtime_error("handoff descriptors");
        }
        try {
            std::string_view remaining(material);
            while (!remaining.empty()) {
                const auto count = write(fd, remaining.data(), remaining.size());
                if (count < 0 && errno == EINTR)
                    continue;
                if (count <= 0)
                    throw std::runtime_error("handoff write");
                remaining.remove_prefix(static_cast<std::size_t>(count));
            }
            if (lseek(fd, 0, SEEK_SET) < 0)
                throw std::runtime_error("handoff rewind");
            if (adapters_.launch_start) {
                int channel[2];
                if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, channel))
                    throw std::runtime_error("start socketpair");
                int enabled = 1;
                if (setsockopt(channel[0], SOL_SOCKET, SO_PASSCRED, &enabled, sizeof(enabled))) {
                    close(channel[0]);
                    close(channel[1]);
                    throw std::runtime_error("start credentials");
                }
                start_workers_.emplace_back(channel[0], std::thread{});
                start_workers_.back().second =
                    std::thread([this,
                                 server = channel[0],
                                 attempt = text(state_.at("attempt"), "attempt_id")] {
                        serve_start(server, attempt);
                    });
                try {
                    pid = adapters_.launch_start(fd, authority, channel[1]);
                } catch (...) {
                    close(channel[1]);
                    throw;
                }
                close(channel[1]);
            } else {
                pid = adapters_.launch_verified(fd, authority);
            }
        } catch (...) {
            close(fd);
            close(authority);
            throw;
        }
        close(fd);
        close(authority);
#else
        throw Rejection("UNSUPPORTED", "file", "handoff", "/handoff", "Linux isolation only");
#endif
    } else {
        pid = adapters_.launch(state_.at("attempt"));
    }
    next = state_;
    next["attempt"]["pid"] = pid;
    if ((adapters_.launch_verified || adapters_.launch_start)) {
        try {
            const auto identity = process_identity(pid);
            next["attempt"]["pid_starttime"] = identity.starttime;
            next["attempt"]["pid_boot_id"] = identity.boot_id;
        } catch (const std::runtime_error&) {
            // A launcher may already have reaped its child. Preserve the accepted
            // attempt, but never grant start permission without instance evidence.
            next["attempt"]["pid_identity_unavailable"] = true;
        }
    }
    commit(next, "process-identity");
    return reply;
}
void Ledger::settle(const Json& e) {
    const auto verified =
        adapters_.verify_start ? adapters_.verify_start(state_.at("attempt"), e) : Json::object();
    if (!matching_start(state_.at("attempt"), verified))
        return;
    // Originals precede the consumption transaction, so recovery can settle this attempt only.
    const auto prefix = "objects/" + text(state_["attempt"], "run_id");
    for (const auto* name : {"start", "confirmation"}) {
        const auto relative = prefix + "-" + name + ".json";
        const auto bytes = text(verified, std::string(name) + "_bytes");
        if (!std::filesystem::exists(store_.root() / relative))
            store_.install(relative, bytes, name);
        else if (store_.read(relative) != bytes)
            throw Rejection("INTEGRITY_FAILED",
                            "attempt",
                            text(state_["attempt"], "attempt_id"),
                            "/binding",
                            "contradictory start originals");
    }
    if (text(state_, "call_state") == "CALLED")
        return;
    auto next = state_;
    next["attempt"]["start_sha256"] = jobmgr::sha256_hex(text(verified, "start_bytes"));
    next["attempt"]["synced_sha256"] = jobmgr::sha256_hex(text(verified, "confirmation_bytes"));
    next["spent_cells"] = next["reserved_cells"];
    next["reserved_cells"] = 0;
    next["reserved"] = 0;
    next["spent"] = 1;
    next["call_state"] = "CALLED";
    next["spent_total"] = next["spent_total"].as<std::uint64_t>() + 1;
    next["debit_transactions"] = next["debit_transactions"].as<std::uint64_t>() + 1;
    commit(next, "consumption");
}
Json Ledger::poll(const Json& e) {
    std::lock_guard guard(mutex_);
    if (!state_.contains("attempt"))
        return Json::object();
    try {
        settle(e);
        if (e.contains("generation_invalidated")) {
            auto next = state_;
            next["generation"] = e.at("generation_invalidated");
            next["publication_barrier"] = true;
            commit(next, "generation");
        }
        if (e.contains("receipt"))
            return publish(e);
        if (e.contains("exited") && e.at("exited").as<bool>()) {
            auto next = state_;
            next["attempt"]["status"] = "failed";
            const auto exit = adapters_.verify_exit ? adapters_.verify_exit(state_.at("attempt"), e)
                                                    : Json::object();
            next["attempt"]["process_cost"] = exit;
            if (text(state_, "call_state") == "CALLED" && exit.contains("tree_clean") &&
                exit.at("tree_clean").as<bool>() && exit.contains("lock_released") &&
                exit.at("lock_released").as<bool>())
                next["busy"] = false;
            commit(next, "exit");
        }
        return state_;
    } catch (const Rejection& ex) {
        return reject(state_.at("attempt"), ex);
    } catch (const std::exception& ex) {
        return reject(state_.at("attempt"),
                      Rejection("PERSISTENCE_FAILED",
                                "attempt",
                                text(state_["attempt"], "attempt_id"),
                                "/binding/attempt_id",
                                ex.what()));
    }
}
Json Ledger::publish(const Json& e) {
    const auto a = state_.at("attempt");
    if (a.contains("result_id")) {
        read_result(a);
        return attempt_reply(a, a);
    }
    auto fail = [&](std::string code, std::string reason) -> void {
        throw Rejection(code, "attempt", text(a, "attempt_id"), "/binding", reason);
    };
    if (state_.at("publication_barrier").as<bool>() ||
        text(a, "generation") != text(state_, "generation"))
        fail("CANCELLED", "publication barrier already committed");
    if (text(state_, "call_state") != "CALLED")
        fail("VERIFICATION_FAILED", "charge not settled");
    if (!adapters_.verify_result)
        fail("VERIFICATION_FAILED", "independent result verifier unavailable");
    const auto verified = adapters_.verify_result(a, e);
    if (!verified.contains("verified") || !verified.at("verified").as<bool>())
        fail("INTEGRITY_FAILED", "result evidence or construction differs from original plan");
    for (const auto* k : {"normal_exit", "tree_clean", "lock_released"})
        if (!verified.contains(k) || !verified.at(k).as<bool>())
            fail("EXECUTION_FAILED", std::string("missing independent ") + k);
    if (!verified.contains("receipt_bytes") || !verified.contains("files") ||
        !verified.contains("cost"))
        fail("VERIFICATION_FAILED", "missing immutable dependencies or process costs");
    const auto raw = text(verified, "receipt_bytes");
    const auto receipt = parse_strict(raw);
    for (const auto* k : {"schema",
                          "binding",
                          "model",
                          "loads",
                          "checks",
                          "dies",
                          "probes",
                          "evidence",
                          "cost",
                          "files",
                          "result_hash"})
        if (!receipt.contains(k))
            fail("VERIFICATION_FAILED", std::string("missing receipt key ") + k);
    auto body = receipt;
    body.erase("result_hash");
    if (text(receipt, "schema") != "screen/1" ||
        digest("result", body) != text(receipt, "result_hash"))
        fail("INTEGRITY_FAILED", "receipt digest mismatch");
    for (const auto* k : {"project_id",
                          "task_id",
                          "design_id",
                          "request_id",
                          "attempt_id",
                          "attempt_no",
                          "generation",
                          "run_id",
                          "process_instance",
                          "pid",
                          "input_hash",
                          "command_hash",
                          "intent_sha256",
                          "source_hash",
                          "physics_hash",
                          "case_sha256",
                          "request_sha256",
                          "start_sha256",
                          "synced_sha256"})
        if (!receipt.at("binding").contains(k) || receipt.at("binding").at(k) != a.at(k))
            fail("INTEGRITY_FAILED", std::string("receipt binding mismatch ") + k);
    Json ids = Json::array();
    for (const auto& d : receipt.at("dies").array_range())
        ids.push_back(d.at("die_id"));
    if (ids != a.at("die_ids"))
        fail("INTEGRITY_FAILED", "die coverage differs from accepted case");
    validate_result_files(receipt.at("files"), verified.at("files"));
    const auto prefix = "objects/" + text(a, "run_id");
    Json deps = Json::array();
    std::set<std::string> names;
    for (const auto& f : verified.at("files").array_range()) {
        const auto name = text(f, "name");
        if (name.empty() || !names.insert(name).second)
            fail("INTEGRITY_FAILED", "duplicate logical file");
        jobmgr::check_snapshot_ref(name);
        const auto sealed =
            seal_file(store_, text(f, "source"), prefix + "-" + name, text(f, "sha256"));
        if (sealed.bytes != f.at("bytes").as<std::uintmax_t>())
            fail("INTEGRITY_FAILED", "sealed file size differs from receipt");
        Json dep = Json::object();
        dep["path"] = sealed.name;
        dep["sha256"] = sealed.sha256;
        dep["bytes"] = sealed.bytes;
        deps.push_back(dep);
    }
    store_.install(prefix + "-receipt.json", raw, "sealed-copy");
    store_.install(prefix + "-cost.json", canonical(verified.at("cost")), "sealed-copy");
    Json index = Json::object();
    index["attempt_id"] = a.at("attempt_id");
    index["binding"] = receipt.at("binding");
    index["receipt"] = prefix + "-receipt.json";
    index["receipt_sha256"] = jobmgr::sha256_hex(raw);
    index["dependencies"] = deps;
    index["originals"] = Json::array();
    for (const auto& [ref, expected] : std::vector<std::pair<std::string, std::string>>{
             {prefix + "/case.json", text(a, "case_sha256")},
             {prefix + "/intent.json", text(a, "intent_sha256")},
             {prefix + "/request.json", text(a, "request_sha256")},
             {prefix + "-start.json", text(a, "start_sha256")},
             {prefix + "-confirmation.json", text(a, "synced_sha256")}}) {
        if (jobmgr::sha256_hex(store_.read(ref)) != expected)
            fail("INTEGRITY_FAILED", "original dependency differs");
        Json original = Json::object();
        original["path"] = ref;
        original["sha256"] = expected;
        index["originals"].push_back(original);
    }
    index["cost"] = prefix + "-cost.json";
    index["cost_sha256"] = jobmgr::sha256_hex(canonical(verified.at("cost")));
    index["isolated"] = false;
    const auto id = "R" + std::to_string(a.at("attempt_no").as<std::uint64_t>());
    auto next = state_;
    next["results"][id] = index;
    next["attempt"]["result_id"] = id;
    next["attempt"]["status"] = "completed";
    next["result_id"] = id;
    next["published"] = next["published"].as<std::uint64_t>() + 1;
    next["created_result_ids"] = next["created_result_ids"].as<std::uint64_t>() + 1;
    next["busy"] = false;
    next["previous_active"] = true;
    commit(next, "result-index");
    auto request = a;
    request["result_id"] = id;
    read_result(request);
    return attempt_reply(a, state_["attempt"]);
}
Json Ledger::evaluate(const Json& c) {
    const auto result = read_result(c);
    const auto& receipt = result.at("receipt");
    const auto die_id = text(c, "die_id");
    Json die = Json::object();
    for (const auto& row : receipt.at("dies").array_range())
        if (text(row, "die_id") == die_id)
            die = row;
    if (die.empty())
        throw Rejection(
            "POINT_MISSING", "die", die_id, "/die_id", "die not present in published receipt");
    Json value = Json::object();
    value["result_id"] = c.at("result_id");
    value["die_id"] = die_id;
    value["limit_C"] = c.at("limit_C");
    value["baseline_result_id"] = c.at("baseline_result_id");
    value["rule_version"] = c.at("rule_version");
    value["margin_K"] = Json::null();
    value["missing"] = Json::array();
    value["eligible"] = false;
    value["new_heat_solves"] = 0;
    auto missing = [&](std::string field, std::string source, std::string reason) {
        Json item = Json::object();
        item["field"] = field;
        item["source"] = source;
        item["reason"] = reason;
        value["missing"].push_back(item);
    };
    if (c.at("limit_C").is_null())
        missing("limit_C", "command", "no temperature limit supplied");
    if (!die.contains("peak_C") || !die.at("peak_C").is_number())
        missing("peak_C", "receipt.json", "published receipt has no saved peak temperature");
    else if (!c.at("limit_C").is_null()) {
        const auto margin = c.at("limit_C").as<double>() - die.at("peak_C").as<double>();
        if (!std::isfinite(margin))
            throw Rejection("INPUT_INVALID", "die", die_id, "/limit_C", "nonfinite margin");
        value["margin_K"] = margin;
    }
    if (c.at("baseline_result_id").is_null())
        missing("baseline_result_id", "command", "no baseline supplied");
    else {
        auto baseline = c;
        baseline["result_id"] = c.at("baseline_result_id");
        read_result(baseline);
    }
    const auto n = state_.at("assessment_no").as<std::uint64_t>() + 1;
    const auto id = "AS" + std::to_string(n);
    auto reply = envelope(c, "completed");
    for (const auto& field : value.object_range())
        reply[field.key()] = field.value();
    reply["assessment_id"] = id;
    reply["assessment_hash"] = digest("assessment", value);
    const auto path = "objects/assessment-" + jobmgr::make_run_id() + ".json";
    store_.install(path, canonical(value), "assessment-copy");
    auto next = state_;
    next["assessment_no"] = n;
    next["created_assessment_ids"] = next["created_assessment_ids"].as<std::uint64_t>() + 1;
    Json index = Json::object();
    index["path"] = path;
    index["assessment_hash"] = reply["assessment_hash"];
    index["result_id"] = c.at("result_id");
    next["assessments"][id] = index;
    Json decision = Json::object();
    decision["command"] = canonical(canonical_command(c));
    decision["reply"] = reply;
    next["requests"][request_key(c)] = decision;
    commit(next, "assessment-index");
    return reply;
}
Json Ledger::read_result(const Json& c) {
    const auto id = text(c, "result_id");
    if (c.contains("field") && text(c.at("field"), "generation") != text(state_, "generation"))
        throw Rejection(
            "STALE_FIELD", "result", id, "/field/generation", "generation no longer active");
    try {
        const auto durable = store_.reopen();
        if (!durable.at("results").contains(id) ||
            durable.at("results").at(id).at("isolated").as<bool>())
            throw std::runtime_error("result absent or isolated");
        const auto& index = durable.at("results").at(id);
        if (text(c, "project_id") != text(index.at("binding"), "project_id"))
            throw Rejection("RESULT_UNAVAILABLE",
                            "result",
                            id,
                            "/result_id",
                            "result belongs to another project");
        const auto raw = store_.read(text(index, "receipt"));
        if (jobmgr::sha256_hex(raw) != text(index, "receipt_sha256") ||
            jobmgr::sha256_hex(store_.read(text(index, "cost"))) != text(index, "cost_sha256"))
            throw std::runtime_error("result readback digest differs");
        for (const auto& original : index.at("originals").array_range())
            if (jobmgr::sha256_hex(store_.read(text(original, "path"))) != text(original, "sha256"))
                throw std::runtime_error("original dependency readback differs");
        for (const auto& f : index.at("dependencies").array_range())
            if (!verify_sealed(
                    store_,
                    {text(f, "path"), text(f, "sha256"), f.at("bytes").as<std::uintmax_t>()}))
                throw std::runtime_error("dependency readback differs");
        if (!index.contains("readback_complete") || !index.at("readback_complete").as<bool>()) {
            auto next = state_;
            next["results"][id]["readback_complete"] = true;
            next["result_readbacks"] = next["result_readbacks"].as<std::uint64_t>() + 1;
            commit(next, "readback");
        }
        auto r = envelope(c, "completed");
        r["result_id"] = id;
        r["receipt"] = parse_strict(raw);
        r["eligible"] = false;
        return r;
    } catch (const Rejection&) {
        throw;
    } catch (const std::exception& ex) {
        if (state_["results"].contains(id) && !state_["results"][id]["isolated"].as<bool>()) {
            auto next = state_;
            next["results"][id]["isolated"] = true;
            next["published"] = next["published"].as<std::uint64_t>() - 1;
            next["queryable"] = false;
            commit(next, "isolation");
        }
        throw Rejection("RESULT_UNAVAILABLE", "result", id, "/result_id", ex.what());
    }
}
} // namespace chipcae::screen
