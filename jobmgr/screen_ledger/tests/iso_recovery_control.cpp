#include "adapter.hpp"
#include "iso_control_noledger.hpp"
#include "verified_submission_v1.hpp"

#include <fcntl.h>
#include <iostream>
#include <sys/mman.h>
using namespace chipcae::screen;
int main(int argc, char** argv) try {
    if (argc == 6 && std::string_view(argv[1]) == "child") {
        const std::string mode = argv[4];
        char token;
        if (read(std::stoi(argv[5]), &token, 1) != 1)
            return 3;
        if (!iso_control_noledger(std::stoi(argv[2])))
            return 4;
        std::cout << mode << ": same input control ALLOW (expected erroneous permission)"
                  << std::endl;
        if (lseek(std::stoi(argv[2]), 0, SEEK_SET) < 0)
            return 5;
        try {
            auto handle = verified_submission_v1::receive(std::stoi(argv[2]), std::stoi(argv[3]));
            if (mode.starts_with("pid_")) {
                verified_submission_v1::authorize_start(handle, std::stoi(argv[3]));
            }
            return (mode == "pid_barrier_ok" || mode == "reopen_ok") ? 0 : 1;
        } catch (const std::exception& e) {
            std::cout << "rejection: " << e.what() << std::endl;
            if (mode == "native_digest_inner")
                return std::string(e.what()) == "native input digest mismatch" ? 0 : 1;
            return (mode == "pid_barrier_early" || mode == "pid_mismatch" ||
                    mode == "reopen_replay" || mode == "reopen_superseded")
                       ? 0
                       : 1;
        }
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
    int material = -1, authority_fd = -1;
    int barrier[2];
    if (pipe(barrier))
        throw std::runtime_error("pipe");
    pid_t child = -1;
    auto wait_child = [&] {
        int status = 0;
        if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status))
            throw std::runtime_error("exec verifier expectation failed");
    };
    adapters.launch_verified = [&](int fd, int authority) -> long {
        material = dup(fd);
        authority_fd = dup(authority);
        child = fork();
        if (child < 0)
            throw std::runtime_error("fork");
        if (!child) {
            close(barrier[1]);
            const auto a = std::to_string(material), b = std::to_string(authority_fd);
            const auto gate = std::to_string(barrier[0]);
            execl(argv[0],
                  argv[0],
                  "child",
                  a.c_str(),
                  b.c_str(),
                  mode.c_str(),
                  gate.c_str(),
                  nullptr);
            _exit(127);
        }
        launched = true;
        if (mode == "pid_barrier_early") {
            if (write(barrier[1], "x", 1) != 1)
                throw std::runtime_error("signal");
            wait_child(); // Parent cannot commit process-identity until callback returns.
        }
        return child;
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
    if (mode != "pid_barrier_early") {
        // Use the production Store recovery/commit path, never hand-write transaction JSON.
        Store recovered(root);
        auto state = recovered.reopen();
        bool changed = false;
        if (mode == "pid_mismatch") {
            state["attempt"]["pid"] = static_cast<long>(getpid()); // Real, distinct parent PID.
            changed = true;
        }
        if (mode == "reopen_replay") {
            state["attempt"]["handoff_authorized"] = false;
            changed = true;
        }
        if (mode == "reopen_superseded") {
            state["attempt"]["attempt_no"] = state["attempt"]["attempt_no"].as<int>() + 1;
            state["attempt"]["attempt_id"] = "replacement-fixture";
            changed = true;
        }
        if (mode == "native_digest_inner") {
            std::string raw;
            char buf[4096];
            for (ssize_t n; (n = read(material, buf, sizeof(buf))) > 0;)
                raw.append(buf, static_cast<std::size_t>(n));
            auto m = parse_strict(raw);
            m["native_input_sha256"] = chipcae::jobmgr::sha256_hex("wrong");
            raw = canonical(m);
            state["attempt"]["native_input_sha256"] = m.at("native_input_sha256");
            state["attempt"]["verified_submission_sha256"] = chipcae::jobmgr::sha256_hex(raw);
            if (ftruncate(material, 0) || lseek(material, 0, SEEK_SET) < 0 ||
                write(material, raw.data(), raw.size()) != static_cast<ssize_t>(raw.size()))
                throw std::runtime_error("material fixture");
            changed = true;
        }
        if (changed) {
            state["sequence"] = state["sequence"].as<std::uint64_t>() + 1;
            recovered.commit(state, "iso-authority-fixture");
        }
        if (lseek(material, 0, SEEK_SET) < 0)
            throw std::runtime_error("rewind");
        if (write(barrier[1], "x", 1) != 1)
            throw std::runtime_error("signal");
        wait_child();
    }
    close(material);
    close(authority_fd);
    close(barrier[0]);
    close(barrier[1]);
    std::filesystem::remove_all(root);
    std::cout << mode << ": exec verifier expectation passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
