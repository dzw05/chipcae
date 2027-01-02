#include "canonical.hpp"
#include "chipcae/jobmgr/local_paths.hpp"
#include "mesh_fixture.hpp"
#include "store.hpp"

#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sys/file.h>
#include <thread>
#include <unistd.h>
using namespace chipcae::screen;
// The deliberately synthetic executor owns no solver or production capability.
int main(int argc, char** argv) {
    if (argc != 4)
        return 2;
    try {
        const std::filesystem::path root = argv[1];
        std::ifstream in(argv[2]);
        const auto a = parse_strict(std::string(std::istreambuf_iterator<char>(in), {}));
        const std::string fault = argv[3];
        if (fault == "entry-interrupted")
            return 3;
        Store store(root, [&](std::string_view boundary, std::string_view operation) {
            const bool failed =
                boundary == "start" &&
                ((fault == "start-install-fails" && operation == "exclusive-install") ||
                 (fault == "start-file-sync-fails" && operation == "file-sync") ||
                 (fault == "start-dir-sync-fails" && operation == "directory-sync"));
            if (failed)
                throw std::runtime_error("executor persistence failure");
        });
        const int lock = open((root / "resource.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) != 0)
            return 4;
        store.install("objects/entry.json", canonical(a), "entry");
        auto start = a;
        start["schema"] = "screen/1";
        start["pid"] = static_cast<long>(getpid());
        start["event"] = "native_solve_started";
        if (fault == "wrong-pid")
            start["pid"] = 0;
        if (fault == "wrong-instance")
            start["process_instance"] = "foreign-instance";
        if (fault == "wrong-binding")
            start["input_hash"] = std::string(64, '0');
        if (fault == "start-half-write")
            store.install("objects/start.json", "{", "start");
        else if (fault != "start-missing")
            store.install("objects/start.json", canonical(start), "start");
        Json sync = Json::object();
        for (const auto* k : {"schema", "attempt_id", "generation", "process_instance", "pid"})
            sync[k] = start.at(k);
        sync["start_sha256"] = chipcae::jobmgr::sha256_hex(canonical(start));
        if (fault == "wrong-original-digest")
            sync["start_sha256"] = std::string(64, '0');
        if (fault != "confirmation-missing" && fault != "confirmation-unsynced" &&
            fault != "intent-only")
            store.install("objects/confirmation.json", canonical(sync), "confirmation");
        if (a.at("case_definition").contains("material_blocks"))
            store.install("artifacts/material-table.json",
                          canonical(test::construct_blocks(a.at("case_definition"),
                                                           a.at("snapshot").at("selection"))),
                          "construction");
        store.install("objects/ready", "ready\n", "ready");
        for (unsigned i = 0; i < 90000 && !std::filesystem::exists(root / "release"); ++i) {
            if (std::filesystem::exists(root / "late-confirmation") &&
                !std::filesystem::exists(root / "objects/confirmation.json"))
                store.install("objects/confirmation.json", canonical(sync), "confirmation");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        Json model = Json::object();
        model["selection"] = a.at("snapshot").at("selection");
        model["planned_cells"] = a.at("snapshot").at("planned_cells");
        model["checker_lock_sha256"] = a.at("checker_lock_sha256");
        const auto model_bytes = canonical(model);
        store.install("artifacts/model.json", model_bytes, "model");
        Json receipt = Json::object();
        receipt["schema"] = "screen/1";
        receipt["binding"] = a;
        receipt["binding"]["pid"] = static_cast<long>(getpid());
        receipt["binding"]["start_sha256"] = chipcae::jobmgr::sha256_hex(canonical(start));
        receipt["binding"]["synced_sha256"] = chipcae::jobmgr::sha256_hex(canonical(sync));
        receipt["model"] = model;
        for (const auto* k : {"loads", "checks", "evidence", "cost"})
            receipt[k] = Json::object();
        receipt["cost"]["synthetic"] = true;
        receipt["probes"] = Json::array();
        receipt["dies"] = Json::array();
        for (const auto& id : a.at("die_ids").array_range()) {
            Json die = Json::object();
            die["die_id"] = id;
            receipt["dies"].push_back(die);
        }
        receipt["files"] = Json::array();
        Json file = Json::object();
        file["name"] = "artifacts/model.json";
        file["path"] = "artifacts/model.json";
        file["bytes"] = model_bytes.size();
        file["sha256"] = chipcae::jobmgr::sha256_hex(model_bytes);
        receipt["files"].push_back(file);
        receipt["result_hash"] = digest("result", receipt);
        store.install("objects/receipt.json", canonical(receipt), "receipt");
        if (fault == "publication-receipt-and-failure")
            store.install("objects/failure.json", "{}", "failure");
        close(lock);
        return fault == "receipt-abnormal-exit" ? 5 : 0;
    } catch (const std::exception&) {
        return 6;
    }
}
