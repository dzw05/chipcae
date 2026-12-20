#pragma once
#include "canonical.hpp"
#include "ledger.hpp"
#include "process.hpp"

#include <chrono>
#include <fstream>
#include <thread>

namespace chipcae::screen::test {
inline std::string bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("fixture read failed: " + path.string());
    return std::string(std::istreambuf_iterator<char>(in), {});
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
            if (exits.contains(text(a, "run_id")))
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        throw std::runtime_error("executor exit not observed");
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
            return cap;
        };
        a.plan = [this](const Json& c) {
            auto snapshot = vectors.at("preview_snapshot");
            auto context = c;
            for (const auto* k : {"op", "request_id", "case", "preview_sha256"})
                context.erase(k);
            snapshot["context"] = context;
            snapshot["selection"]["settings"]["pc"] = pc;
            return snapshot;
        };
        a.limits = [this](const Json&) {
            Json limits = Json::object();
            if (controls.contains("server_heat_solves"))
                limits["heat_solves"] = controls.at("server_heat_solves");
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
            auto pid = process.start(text(attempt, "run_id"), command, &error);
            if (!pid)
                throw std::runtime_error(error);
            owned[text(attempt, "run_id")] = attempt;
            wait_ready(attempt);
            return *pid;
        };
        a.terminate = [this](const Json& attempt) { process.terminate(text(attempt, "run_id")); };
        a.verify_start = [this](const Json& attempt, const Json&) -> Json {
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
        a.observations = [this](const Json&) {
            std::uint64_t count = 0;
            if (std::filesystem::exists(root / "executor"))
                for (const auto& entry : std::filesystem::directory_iterator(root / "executor"))
                    if (entry.is_directory() &&
                        std::filesystem::exists(entry.path() / "objects/entry.json"))
                        ++count;
            Json observed = Json::object();
            observed["real_entries"] = count;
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
            else if (fault() == "consumption-commit")
                hit = boundary == "consumption" && operation == "exclusive-install";
            if (hit) {
                fired = true;
                throw std::runtime_error("injected " + std::string(boundary) + "/" +
                                         std::string(operation));
            }
        };
    }
};
} // namespace chipcae::screen::test
