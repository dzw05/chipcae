#include "canonical.hpp"
#include "chipcae/jobmgr/local_paths.hpp"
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
        Store store(root);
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
        else if (fault != "start-missing" && fault != "start-install-fails" &&
                 fault != "start-file-sync-fails" && fault != "start-dir-sync-fails")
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
        store.install("objects/ready", "ready\n", "ready");
        for (unsigned i = 0; i < 90000 && !std::filesystem::exists(root / "release"); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        close(lock);
        return fault == "receipt-abnormal-exit" ? 5 : 0;
    } catch (const std::exception&) {
        return 6;
    }
}
