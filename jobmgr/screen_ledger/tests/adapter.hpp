#pragma once
#include "canonical.hpp"
#include "chipcae/jobmgr/local_paths.hpp"
#include "evidence.hpp"
#include "ledger.hpp"
#include "process.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <fcntl.h>
#include <fstream>
#include <sys/file.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace chipcae::screen::test {
inline std::string bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("fixture read failed: " + path.string());
    return std::string(std::istreambuf_iterator<char>(in), {});
}
inline void replace_fixture(const std::filesystem::path& path, std::string_view raw) {
    if (std::filesystem::exists(path))
        std::filesystem::permissions(
            path, std::filesystem::perms::owner_write, std::filesystem::perm_options::add);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        throw std::runtime_error("cannot corrupt controlled fixture");
    out.write(raw.data(), static_cast<std::streamsize>(raw.size()));
    out.close();
    if (!out)
        throw std::runtime_error("fixture corruption write failed");
}
class Factory {
public:
    Json controls = Json::object();
    std::filesystem::path root;
    Json vectors = parse_strict(bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "vectors.json"));
    Json material = Json::null();
    std::string pc = "GMG-z-A";
    std::string lock_corruption;
    Process process;
    Json owned = Json::object();
    Json exits = Json::object();
    bool fired = false;
    bool death_armed = false;
    int fault_exit = 0;
    bool death_requested() const {
        return (controls.contains("fault") && controls.at("fault").is_object() &&
                text(controls.at("fault"), "failure") == "process-death") ||
               fault() == "crash-after-reserve" || fault() == "intent-only" ||
               fault() == "publication-lost-response";
    }
    bool death_on_handle() const {
        if (fired || !death_requested())
            return false;
        if (fault() == "crash-after-reserve" || fault() == "intent-only")
            return true;
        if (!controls.at("fault").is_object())
            return false;
        const auto b = text(controls.at("fault"), "boundary");
        return b == "mkdir-parent-sync" || b == "request-decision" || b == "reservation" ||
               b == "intent";
    }
    Json writer_death(const std::function<Json()>& action) {
        death_armed = true;
        const auto pid = fork();
        if (pid < 0) {
            death_armed = false;
            throw std::runtime_error("writer death helper fork failed");
        }
        if (pid == 0) {
            try {
                action();
            } catch (...) {
                _exit(88);
            }
            _exit(87); // A missing injection is a failure, never a successful test.
        }
        int status = 0;
        pid_t result;
        do {
            result = waitpid(pid, &status, 0);
        } while (result < 0 && errno == EINTR);
        death_armed = false;
        if (result != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 86)
            throw std::runtime_error("writer death injection was not reached");
        fired = true;
        fault_exit = WEXITSTATUS(status);
        Json observation = Json::object();
        observation["writer_process_exit"] = fault_exit;
        return observation;
    }
    Json prepared = Json::object();
    Json current_case = Json::object();
    std::uint64_t baseline_dispatches = 0, baseline_entries = 0;
    std::optional<std::uint64_t> selected_cells;
    std::uint64_t delivery_bytes = 0;

    Json snapshot(const Json& c) const {
        auto result = vectors.at("preview_snapshot");
        auto context = c;
        for (const auto* k : {"op", "request_id", "case", "preview_sha256"})
            context.erase(k);
        result["context"] = context;
        result["selection"]["settings"]["pc"] = pc;
        result["selection"]["method"] = c.at("method");
        if (selected_cells) {
            auto count = *selected_cells;
            std::uint64_t nx = std::max<std::uint64_t>(
                1, static_cast<std::uint64_t>(std::cbrt(static_cast<double>(count))));
            while (count % nx != 0)
                --nx;
            const auto remaining = count / nx;
            std::uint64_t ny = std::max<std::uint64_t>(
                1, static_cast<std::uint64_t>(std::sqrt(static_cast<double>(remaining))));
            while (remaining % ny != 0)
                --ny;
            const auto nz = remaining / ny;
            const std::array<std::uint64_t, 3> sizes{nx, ny, nz};
            const std::array<std::string, 3> names{"x", "y", "z"};
            for (std::size_t axis = 0; axis < sizes.size(); ++axis) {
                auto& values = result["selection"]["axes_m"][names[axis]];
                values = Json::array();
                for (std::uint64_t i = 0; i <= sizes[axis]; ++i)
                    values.push_back(static_cast<double>(i) * 1e-6);
            }
            result["planned_cells"] = count;
        }
        return result;
    }
    std::string prepare(std::string_view raw, Ledger& ledger) {
        Json c;
        try {
            c = parse_strict(raw);
            validate_envelope(c);
        } catch (const Rejection&) {
            return std::string(raw);
        }
        const auto op = text(c, "op");
        if (op != "submit" && op != "preview")
            return std::string(raw);
        const auto key = canonical(Json::array({c.at("project_id"), c.at("request_id")}));
        if (prepared.contains(key))
            return text(prepared[key], "raw") == raw ? text(prepared[key], "effective")
                                                     : std::string(raw);
        bool changed = false;
        if (!material.is_null()) {
            c["case"]["material_evidence"] = material;
            changed = true;
        }
        if (controls.contains("material_block")) {
            c["case"]["material_blocks"] = Json::array({controls.at("material_block")});
            c["case"]["material_evidence"] =
                parse_strict(R"({"layout":null,"recovery":{"source":"synthetic-block"}})");
            changed = true;
        }
        if (controls.contains("boundary_fixture")) {
            const auto& boundary = controls.at("boundary_fixture");
            const auto dimension = text(boundary, "dimension");
            const auto value = boundary.at("value").as<std::uint64_t>();
            if (dimension == "structured_cells" || dimension == "hmm_cells") {
                selected_cells = value;
                c["budget"]["mesh_cells"] = value;
                c["budget"]["total_heat_cells"] = value * 2;
                if (dimension == "hmm_cells") {
                    c["method"] = "fvm_hmm_face/1";
                    c["checker_lock_sha256"] = std::string(64, 'b');
                }
                changed = true;
            }
            if (dimension == "input_bytes") {
                auto original = bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "case-v3.json");
                if (value < original.size())
                    throw std::runtime_error("input fixture cannot shrink original");
                original.insert(0, static_cast<std::size_t>(value) - original.size(), ' ');
                replace_fixture(root / "delivered-case.json", original);
                delivery_bytes = original.size();
            }
        }
        if (changed) {
            const auto identity = input_identity(c.at("case"));
            for (const auto* k : {"input_hash", "physics_hash"})
                c[k] = identity.at(k);
        }
        const bool version = !c.at("design_parent_id").is_null();
        if ((changed || version) && op == "submit") {
            auto preview = c;
            preview["op"] = "preview";
            preview["request_id"] = "fixture-preview/" + text(c, "request_id");
            preview.erase("preview_sha256");
            const auto response = ledger.handle(preview.to_string());
            if (!response.contains("preview_sha256"))
                throw std::runtime_error("fixture preview failed: " + response.to_string());
            c["preview_sha256"] = response.at("preview_sha256");
        }
        current_case = c.at("case");
        Json record = Json::object();
        record["raw"] = raw;
        record["effective"] = c.to_string();
        prepared[key] = record;
        return c.to_string();
    }
    void seed_previous(Ledger& ledger) {
        const auto saved = controls;
        controls.erase("server_heat_solves");
        auto c = vectors.at("submit_without_case");
        c["case"] = parse_strict(bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "case-v3.json"));
        c["design_id"] = "previous-version";
        c["request_id"] = "fixture-previous-submit";
        auto preview = c;
        preview["op"] = "preview";
        preview["request_id"] = "fixture-previous-preview";
        preview.erase("preview_sha256");
        const auto planned = ledger.handle(preview.to_string());
        c["preview_sha256"] = planned.at("preview_sha256");
        const auto accepted = ledger.handle(c.to_string());
        if (text(accepted, "status") != "accepted")
            throw std::runtime_error("prior-result fixture submit failed");
        ledger.poll(Json::object());
        const auto attempt = ledger.observe().at("attempt");
        finish(attempt);
        Json event = Json::object();
        event["receipt"] = true;
        const auto result = ledger.poll(event);
        if (!result.contains("result_id"))
            throw std::runtime_error("prior-result fixture publication failed: " +
                                     result.to_string());
        controls = saved;
        baseline_dispatches = ledger.observe().at("dispatches").as<std::uint64_t>();
        baseline_entries = 1;
    }

    std::string fault() const { return text(controls, "fault"); }
    std::filesystem::path evidence_root(const Json& a) const {
        return root / "executor" / text(a, "attempt_id");
    }
    void wait_ready(const Json& a) {
        const auto path = evidence_root(a) / "objects/ready";
        for (unsigned i = 0; i < 500; ++i) {
            collect();
            if (std::filesystem::exists(path) || exits.contains(text(a, "run_id")))
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        throw std::runtime_error("executor failed to establish evidence boundary");
    }
    void collect() {
        for (const auto& exit : process.reap()) {
            Json record = Json::object();
            record["normal_exit"] = exit.normal_exit;
            record["code"] = exit.code;
            exits[exit.run_id] = record;
        }
    }
    void finish(const Json& a, bool kill = false) {
        if (!owned.contains(text(a, "run_id")))
            return;
        if (kill)
            process.terminate(text(a, "run_id"));
        else {
            std::ofstream out(evidence_root(a) / "release");
            out << "release\n";
        }
        for (unsigned i = 0; i < 1000; ++i) {
            collect();
            if (exits.contains(text(a, "run_id"))) {
                const auto closed = process.close_resource([&] {
                    const int fd =
                        open((evidence_root(a) / "resource.lock").c_str(), O_RDWR | O_CLOEXEC);
                    if (fd < 0)
                        return false;
                    const bool released = flock(fd, LOCK_EX | LOCK_NB) == 0;
                    close(fd);
                    return released; // This test binary has no descendant creation path.
                });
                if (!closed)
                    throw std::runtime_error("synthetic executor resource did not close");
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        throw std::runtime_error("executor exit not observed");
    }
    void tamper_artifacts(const Json& attempt) {
        const auto eroot = evidence_root(attempt);
        if (!std::filesystem::exists(eroot / "objects/receipt.json"))
            return;
        auto receipt = parse_strict(bytes(eroot / "objects/receipt.json"));
        auto model = parse_strict(bytes(eroot / "artifacts/model.json"));
        bool changed = false;
        if (controls.contains("tamper") && controls.at("tamper").contains("field")) {
            auto* value = &model["selection"];
            const auto field = text(controls.at("tamper"), "field");
            std::size_t begin = 0;
            for (;;) {
                const auto end = field.find('.', begin);
                const auto key = field.substr(begin, end == std::string::npos ? end : end - begin);
                if (end == std::string::npos) {
                    (*value)[key] = controls.at("tamper").at("value");
                    break;
                }
                value = &(*value)[key];
                begin = end + 1;
            }
            changed = true;
        }
        if (fault() == "publication-swapped-mesh") {
            model["selection"]["settings"]["pc"] = "foreign-PC";
            changed = true;
        }
        if (fault() == "publication-wrong-signature") {
            model["checker_lock_sha256"] = std::string(64, '0');
            changed = true;
        }
        if (changed) {
            const auto raw = canonical(model);
            replace_fixture(eroot / "artifacts/model.json", raw);
            receipt["model"] = model;
            receipt["files"][0]["bytes"] = raw.size();
            receipt["files"][0]["sha256"] = jobmgr::sha256_hex(raw);
        }
        if (fault() == "publication-missing-die") {
            receipt["dies"].erase(receipt["dies"].array_range().begin());
            changed = true;
        }
        if (changed) {
            receipt.erase("result_hash");
            receipt["result_hash"] = digest("result", receipt);
            replace_fixture(eroot / "objects/receipt.json", canonical(receipt));
        }
        if (fault() == "publication-replaced-attachment") {
            replace_fixture(eroot / "artifacts/model.json", "replaced");
        }
    }
    Adapters adapters() {
        Adapters a;
        a.original_task = [this](const Json& c) {
            const auto id = text(c, "task_id");
            return controls.contains("aliases") && controls.at("aliases").contains(id)
                       ? controls.at("aliases").at(id).as<std::string>()
                       : id;
        };
        a.capability = [this](const Json& c) -> Json {
            if (text(controls, "signed_fixture") != "independent-test-double" ||
                !lock_corruption.empty())
                return Json::object();
            const auto method = text(c, "method");
            if (method != "cc_struct_tpfa/1" && method != "fvm_hmm_face/1")
                return Json::object();
            Json cap = Json::object();
            cap["method"] = method;
            cap["method_version"] = "1";
            cap["capability_version"] = "C1";
            cap["checker_lock_sha256"] =
                method == "cc_struct_tpfa/1" ? std::string(64, 'a') : std::string(64, 'b');
            if (controls.contains("method_locks") && controls.at("method_locks").contains(method))
                cap["checker_lock_sha256"] = controls.at("method_locks").at(method);
            cap["limits"] = Json::object();
            cap["limits"]["mesh_cells"] = method == "cc_struct_tpfa/1" ? 1000000 : 53000;
            cap["solver_version"] = "synthetic-executor/1";
            cap["physics"] = Json::array({Json("steady_thermal")});
            cap["units"] = parse_strict(R"({"length":"m","temperature":"K","power":"W"})");
            for (const auto* key : {"metrics", "fields", "reuse"})
                cap[key] = Json::array();
            cap["checks"] = Json::object();
            cap["checks"]["items"] = Json::array();
            cap["methods"] = Json::array();
            Json row = Json::object();
            for (const auto* key : {"method", "method_version", "limits", "checker_lock_sha256"})
                row[key] = cap.at(key);
            row["tensor_kinds"] = Json::array({Json("scalar"), Json("diag3")});
            row["resolution_modes"] = Json::array({Json("global_structured")});
            cap["methods"].push_back(row);
            return cap;
        };
        a.plan = [this](const Json& c) { return snapshot(c); };
        a.validate = [](const Json& c) {
            // Certified synthetic factory inputs only. This callback is absent
            // from the production default and makes no engineering findings.
            Json checked = Json::object();
            checked["schema"] = "screen-power/1";
            checked["checker_lock_sha256"] = c.at("checker_lock_sha256");
            checked["ok"] = true;
            checked["case"] = c.at("case");
            checked["errors"] = Json::array();
            return checked;
        };
        a.source = [this](const Json&) {
            const auto raw = bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "case-v3.json");
            Json original = Json::object();
            original["source_hash"] = jobmgr::sha256_hex(raw);
            original["input_bytes"] = delivery_bytes ? delivery_bytes : raw.size();
            return original;
        };
        a.preview_lookup = [this](const Json& c) -> Json {
            const auto snapshot = vectors.at("preview_snapshot");
            return digest("preview", snapshot) == text(c, "preview_sha256") ? snapshot
                                                                            : Json(Json::object());
        };
        a.limits = [this](const Json&) {
            Json limits = Json::object();
            if (controls.contains("server_heat_solves"))
                limits["heat_solves"] = controls.at("server_heat_solves");
            if (controls.contains("boundary_fixture")) {
                const auto& boundary = controls.at("boundary_fixture");
                const auto dimension = text(boundary, "dimension");
                const auto value = boundary.at("value");
                if (dimension == "versions")
                    limits["registered_versions"] = value;
                else if (dimension == "cumulative_cells")
                    limits["total_heat_cells"] = value;
                else if (dimension == "server_heat_solves")
                    limits["heat_solves"] = value;
                else if (dimension == "resource_cells")
                    limits["mesh_cells"] = value;
                else if (dimension == "checked_product")
                    limits["planned_shape"] = Json::array({value, value, value});
            }
            return limits;
        };
        a.close_dispatch = [this](const Json&) { return fault() == "cancel-before-intent"; };
        a.launch = [this](const Json& attempt) -> long {
            if (fault() == "spawn-fails")
                return -1;
            const auto eroot = evidence_root(attempt);
            std::filesystem::create_directories(eroot.parent_path());
            const auto request = eroot.parent_path() / (text(attempt, "attempt_id") + ".json");
            {
                std::ofstream out(request);
                out << canonical(attempt);
            }
            jobmgr::detail::LaunchCommand command;
            command.program = SCREEN_TEST_EXECUTOR;
            command.arguments = {eroot.string(), request.string(), fault()};
            std::string error;
            if (!process.acquire_resource(
                    root / "resource-claim", text(attempt, "process_instance"), &error))
                throw std::runtime_error(error);
            auto pid = process.start(text(attempt, "run_id"), command, &error);
            if (!pid)
                throw std::runtime_error(error);
            owned[text(attempt, "run_id")] = attempt;
            wait_ready(attempt);
            return *pid;
        };
        a.terminate = [this](const Json& attempt) { process.terminate(text(attempt, "run_id")); };
        a.verify_start = [this](const Json& attempt, const Json&) -> Json {
            if (controls.contains("tamper") && controls.at("tamper").contains("layer")) {
                Json chain = Json::object();
                const auto layer = text(controls.at("tamper"), "layer");
                chain[layer] = Json::object();
                chain[layer]["checker_lock_sha256"] =
                    controls.at("tamper").at("checker_lock_sha256");
                validate_lock_bindings(chain, text(controls, "external_lock_sha256"));
            }
            Json proof = Json::object();
            const auto path = evidence_root(attempt) / "objects";
            try {
                if (!std::filesystem::exists(path / "ready"))
                    return proof;
                proof["start_bytes"] = bytes(path / "start.json");
                proof["confirmation_bytes"] = bytes(path / "confirmation.json");
                proof["pid"] = attempt.at("pid");
                proof["durable_originals"] = true;
            } catch (const std::exception&) {
                return Json::object();
            }
            return proof;
        };
        a.verify_exit = [this](const Json& attempt, const Json&) {
            collect();
            Json exit = exits.contains(text(attempt, "run_id")) ? exits.at(text(attempt, "run_id"))
                                                                : Json::object();
            exit["tree_clean"] = exits.contains(text(attempt, "run_id"));
            exit["lock_released"] = false;
            const auto file = evidence_root(attempt) / "resource.lock";
            const int fd = open(file.c_str(), O_RDWR | O_CLOEXEC);
            if (fd >= 0) {
                exit["lock_released"] = flock(fd, LOCK_EX | LOCK_NB) == 0;
                close(fd);
            }
            return exit;
        };
        a.verify_result = [this](const Json& attempt, const Json&) {
            Json verified = Json::object();
            const auto eroot = evidence_root(attempt);
            const auto receipt_bytes = bytes(eroot / "objects/receipt.json");
            const auto receipt = parse_strict(receipt_bytes);
            const auto model_bytes = bytes(eroot / "artifacts/model.json");
            const auto model = parse_strict(model_bytes);
            verified["verified"] =
                !std::filesystem::exists(eroot / "objects/failure.json") &&
                model.at("selection") == attempt.at("snapshot").at("selection") &&
                model.at("planned_cells") == attempt.at("snapshot").at("planned_cells") &&
                model.at("checker_lock_sha256") == attempt.at("checker_lock_sha256");
            verified["normal_exit"] =
                exits.contains(text(attempt, "run_id")) &&
                exits.at(text(attempt, "run_id")).at("normal_exit").as<bool>() &&
                exits.at(text(attempt, "run_id")).at("code").as<int>() == 0;
            // This executor is a single child with no fork/exec API. This fixture
            // proof must never be used as production process-tree containment.
            verified["tree_clean"] = verified.at("normal_exit");
            verified["lock_released"] = false;
            const int fd = open((eroot / "resource.lock").c_str(), O_RDWR | O_CLOEXEC);
            if (fd >= 0) {
                verified["lock_released"] = flock(fd, LOCK_EX | LOCK_NB) == 0;
                close(fd);
            }
            verified["receipt_bytes"] = receipt_bytes;
            verified["files"] = Json::array();
            for (const auto& f : receipt.at("files").array_range()) {
                auto source = f;
                source["source"] = (eroot / text(f, "path")).string();
                verified["files"].push_back(source);
            }
            verified["cost"] = exits.at(text(attempt, "run_id"));
            return verified;
        };
        a.observations = [this](const Json& state) {
            std::uint64_t count = 0;
            if (std::filesystem::exists(root / "executor"))
                for (const auto& entry : std::filesystem::directory_iterator(root / "executor"))
                    if (entry.is_directory() &&
                        std::filesystem::exists(entry.path() / "objects/entry.json"))
                        ++count;
            Json observed = Json::object();
            observed["real_entries"] = count - baseline_entries;
            observed["dispatches"] =
                state.at("dispatches").as<std::uint64_t>() - baseline_dispatches;
            observed["test_prepared_commands"] = prepared;
            observed["test_fault_applied"] = fired;
            observed["test_fault_exit"] = fault_exit;
            return observed;
        };
        return a;
    }
    FaultHook hook() {
        return [this](std::string_view boundary, std::string_view operation) {
            if (fired)
                return;
            bool hit = false;
            if (controls.contains("fault") && controls.at("fault").is_object())
                hit = text(controls.at("fault"), "boundary") == boundary &&
                      text(controls.at("fault"), "failure") == operation;
            else if (fault() == "crash-after-reserve")
                hit = boundary == "reservation" && operation == "process-death";
            else if (fault() == "intent-only")
                hit = boundary == "intent" && operation == "process-death";
            else if (fault() == "publication-pre-commit")
                hit = boundary == "result-index" && operation == "exclusive-install";
            else if (fault() == "publication-lost-response")
                hit = boundary == "result-index" && operation == "process-death";
            else if (fault() == "publication-corrupt-readback" && boundary == "result-index" &&
                     operation == "process-death") {
                for (const auto& entry : std::filesystem::directory_iterator(root / "objects")) {
                    if (entry.path().filename().string().ends_with("-receipt.json")) {
                        replace_fixture(entry.path(), "corrupt");
                    }
                }
                fired = true;
            } else if (fault() == "consumption-commit")
                hit = boundary == "consumption" && operation == "exclusive-install";
            if (hit) {
                fired = true;
                if (death_armed && operation == "process-death")
                    _exit(86);
                throw std::runtime_error("injected " + std::string(boundary) + "/" +
                                         std::string(operation));
            }
        };
    }
};
} // namespace chipcae::screen::test
