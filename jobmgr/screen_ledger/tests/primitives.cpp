#include "ledger.hpp"
#include "process.hpp"
#include "publication.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
using namespace chipcae::screen;
namespace {
void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
void signal(const std::filesystem::path& file) {
    std::ofstream out(file);
    out << "ready\n";
    out.close();
    require(static_cast<bool>(out), "test signal write failed");
}
void wait_file(const std::filesystem::path& file) {
    for (unsigned i = 0; i < 1000; ++i) {
        if (std::filesystem::exists(file))
            return;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    throw std::runtime_error("test worker did not reach barrier");
}
int tree_worker(const std::filesystem::path& root) {
    const auto child = fork();
    if (child < 0)
        return 3;
    if (child == 0) {
        signal(root / "descendant-ready");
        wait_file(root / "descendant-release");
        signal(root / "descendant-exited");
        _exit(0);
    }
    wait_file(root / "parent-release");
    return 0; // The descendant deliberately survives and is reparented.
}
} // namespace
int main(int argc, char** argv) try {
    if (argc == 3 && std::string_view(argv[1]) == "--tree-worker")
        return tree_worker(argv[2]);
    require(argc == 2, "output directory argument required");
    const auto root = std::filesystem::absolute(argv[1]);
    std::filesystem::create_directories(root);
    {
        Store store(root / "stream");
        constexpr auto expected =
            "5bcd44e1ae4d34173b36402d6b2f1ecdb3460aac1d66937a5fcc92beb5ec6779";
        // Independent expectation: hashlib over b'0123456789abcdef' * 196608.
        std::string chunk;
        for (unsigned i = 0; i < 4096; ++i)
            chunk += "0123456789abcdef";
        store.install_stream(
            "objects/large",
            [&](const Store::Sink& sink) {
                for (unsigned i = 0; i < 48; ++i)
                    sink(chunk);
            },
            "large-copy");
        require(store.verify("objects/large", 3145728, expected), "streamed 3 MiB digest mismatch");
        bool replaced = false;
        try {
            store.install("objects/large", "replacement", "exclusive");
            replaced = true;
        } catch (const std::exception&) {
        }
        require(!replaced && store.verify("objects/large", 3145728, expected),
                "exclusive installation overwrote original");
        bool locked = false;
        try {
            Store duplicate(root / "stream");
        } catch (const std::exception&) {
            locked = true;
        }
        require(locked, "second writer acquired lock");
    }
    {
        auto declared = parse_strict(
            R"([{"name":"mesh","path":"mesh.bin","bytes":1,"sha256":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}])");
        auto verified = declared;
        verified[0]["source"] = "controlled-copy";
        validate_result_files(declared, verified);
        for (unsigned mode = 0; mode < 5; ++mode) {
            auto bad = verified;
            if (mode == 0)
                bad.clear();
            if (mode == 1)
                bad[0]["bytes"] = 2;
            if (mode == 2)
                bad[0]["path"] = "other.bin";
            if (mode == 3)
                bad[0]["name"] = "other";
            if (mode == 4)
                bad.push_back(bad[0]);
            bool rejected = false;
            try {
                validate_result_files(declared, bad);
            } catch (const Rejection& error) {
                rejected = error.code == "INTEGRITY_FAILED" && error.kind == "file" &&
                           error.field == "/files";
            }
            require(rejected, "receipt dependency drift accepted");
        }
    }
    {
        Store store(root / "failure", [](std::string_view, std::string_view op) {
            if (op == "file-sync")
                throw std::runtime_error("sync fault");
        });
        try {
            store.install("objects/rejected", "incomplete", "copy");
        } catch (const std::exception&) {
        }
        require(!std::filesystem::exists(root / "failure/objects/rejected"),
                "unsynced object became visible");
    }
    {
        const auto pid = fork();
        require(pid >= 0, "resource owner fork failed");
        if (pid == 0) {
            Process owner;
            std::string error;
            if (!owner.acquire_resource(root / "resource-death", "original-instance", &error))
                _exit(2);
            _exit(86);
        }
        int status = 0;
        require(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 86,
                "resource owner did not die at durable barrier");
        Process replacement;
        std::string error;
        require(!replacement.acquire_resource(root / "resource-death", "replacement", &error),
                "reopen granted uncertain resource claim");
    }
    {
        Ledger ledger(root / "disabled");
        const auto reply = ledger.handle(
            R"({"schema":"screen/1","project_id":"P","request_id":"Q","op":"capabilities","generation":"G","method":"cc_struct_tpfa/1"})");
        require(text(reply, "code") == "UNSUPPORTED" &&
                    ledger.observe().at("dispatches").as<unsigned>() == 0,
                "default adapter enabled execution");
        auto query = parse_strict(
            R"({"schema":"screen/1","project_id":"P","request_id":"optional-generation","op":"capabilities","method":"cc_struct_tpfa/1"})");
        validate_envelope(query);
        query["generation"] = 3;
        bool bad_generation = false;
        try {
            validate_envelope(query);
        } catch (const Rejection& e) {
            bad_generation = e.code == "INPUT_INVALID" && e.field == "/generation";
        }
        require(bad_generation, "capabilities accepted invalid optional generation");
        std::cout << "capabilities: omitted generation accepted; numeric generation rejected\n";
        const auto invalid = ledger.handle(
            R"({"schema":"screen/1","project_id":"P","request_id":"bad","op":"cancel","extra":1})");
        require(invalid.at("errors").size() == 4,
                "known envelope did not report every missing/unknown key");
        std::string last;
        for (const auto& e : invalid.at("errors").array_range()) {
            const auto path = text(e, "field");
            require(last.empty() || last < path, "diagnostics not in stable pointer order");
            last = path;
        }
        try {
            parse_strict(R"({"request_id":"Q","case":{"materials":[{"k/x":1,"k/x":2}]}})");
            throw std::runtime_error("duplicate accepted");
        } catch (const Rejection& e) {
            require(e.field == "/case/materials/0/k~1x",
                    "duplicate key pointer lost nesting or escaping");
        }
    }
    {
        const auto control = root / "tree-control";
        std::filesystem::create_directories(control);
        Process process;
        std::string error;
        require(process.acquire_resource(root / "tree-resource", "tree-instance", &error),
                "tree resource claim failed");
        chipcae::jobmgr::detail::LaunchCommand command;
        command.program = std::filesystem::absolute(argv[0]).string();
        command.arguments = {"--tree-worker", control.string()};
        require(process.start("tree-run", command, &error).has_value(), "tree worker start failed");
        wait_file(control / "descendant-ready");
        process.reap(); // Observe the descendant while its original parent still exists.
        signal(control / "parent-release");
        bool reaped = false;
        for (unsigned i = 0; i < 1000 && !reaped; ++i) {
            reaped = !process.reap().empty();
            if (!reaped)
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        require(reaped, "tree parent not reaped");
        const bool closed = process.close_resource([] { return true; });
        signal(control / "descendant-release");
        wait_file(control / "descendant-exited");
        require(!closed && !process.tree_cleanup_verified(),
                "live reparented descendant was treated as a clean tree");
    }
    std::cout << "supplemental primitives passed: streaming, exclusive install, writer lock, "
                 "failed sync, owner death, protocol, reparented descendant\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
