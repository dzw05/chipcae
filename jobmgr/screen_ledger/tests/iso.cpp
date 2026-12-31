#include "adapter.hpp"
#include "verified_submission_v1.hpp"

#include <iostream>
#include <sys/mman.h>
using namespace chipcae::screen;
int main(int argc, char** argv) try {
    if (argc == 5 && std::string_view(argv[1]) == "child") {
        bool accepted = false;
        try {
            auto handle = verified_submission_v1::receive(std::stoi(argv[2]), std::stoi(argv[3]));
            accepted = !handle.native_bytes().empty();
        } catch (const std::exception&) {
        }
        return accepted == (std::string_view(argv[4]) == "roundtrip") ? 0 : 1;
    }
    if (argc != 2)
        return 2;
    const std::string mode = argv[1];
    auto root =
        std::filesystem::temp_directory_path() / ("ledger-iso-" + chipcae::jobmgr::make_run_id());
    test::Factory factory;
    factory.root = root;
    factory.controls["signed_fixture"] = "independent-test-double";
    auto adapters = factory.adapters();
    bool launched = false;
    adapters.launch_verified = [&](int fd, int authority) -> long {
        std::string raw;
        char buffer[4096];
        for (;;) {
            const auto n = read(fd, buffer, sizeof(buffer));
            if (n <= 0)
                break;
            raw.append(buffer, static_cast<std::size_t>(n));
        }
        auto m = parse_strict(raw);
        if (mode == "tampered")
            raw += " ";
        if (mode == "process_instance") {
            m["process_instance"] = "forged";
            raw = canonical(m);
        }
        if (mode == "attempt_no") {
            m["attempt_no"] = 999;
            raw = canonical(m);
        }
        if (mode == "native_bytes") {
            m["native_bytes"] = "changed";
            raw = canonical(m);
        }
        if (mode == "forged") {
            m["attempt_id"] = "nonexistent";
            m["native_input_sha256"] = chipcae::jobmgr::sha256_hex(text(m, "native_bytes"));
            raw = canonical(m);
        }
        if (ftruncate(fd, 0) || lseek(fd, 0, SEEK_SET) < 0 ||
            write(fd, raw.data(), raw.size()) != static_cast<ssize_t>(raw.size()) ||
            lseek(fd, 0, SEEK_SET) < 0)
            throw std::runtime_error("test material write");
        const auto pid = fork();
        if (pid < 0)
            throw std::runtime_error("fork");
        if (!pid) {
            const auto a = std::to_string(fd), b = std::to_string(authority);
            execl(argv[0], argv[0], "child", a.c_str(), b.c_str(), mode.c_str(), nullptr);
            _exit(127);
        }
        int status = 0;
        if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status))
            throw std::runtime_error("exec verifier failed");
        launched = true;
        return pid;
    };
    {
        Ledger ledger(root, adapters);
        auto c = factory.vectors.at("submit_without_case");
        c["case"] =
            parse_strict(test::bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "case-v3.json"));
        auto preview = c;
        preview["op"] = "preview";
        preview["request_id"] = "iso-preview";
        preview.erase("preview_sha256");
        const auto plan = ledger.handle(factory.prepare(preview.to_string(), ledger));
        if (!plan.contains("preview_sha256"))
            throw std::runtime_error(plan.to_string());
        c["preview_sha256"] = plan.at("preview_sha256");
        const auto reply = ledger.handle(factory.prepare(c.to_string(), ledger));
        if (!launched || text(reply, "status") != "accepted")
            throw std::runtime_error("real ledger did not launch: " + reply.to_string());
    }
    std::filesystem::remove_all(root);
    std::cout << mode << ": exec verifier expectation passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
