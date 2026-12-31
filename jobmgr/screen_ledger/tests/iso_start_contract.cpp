#include "adapter.hpp"
#include "verified_submission_v1.hpp"

#include <fcntl.h>
#include <iostream>
#include <sys/mman.h>
#include <sys/socket.h>
using namespace chipcae::screen;
int main(int argc, char** argv) try {
    if (argc == 7 && std::string_view(argv[1]) == "child") {
        const std::string mode = argv[4];
        char token;
        if (read(std::stoi(argv[5]), &token, 1) != 1)
            return 3;
        try {
            auto handle = verified_submission_v1::receive(std::stoi(argv[2]), std::stoi(argv[3]));
            int start = std::stoi(argv[6]);
            int forged[2] = {-1, -1};
            if (mode == "start_channel_forged") {
                if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, forged))
                    return 4;
                if (send(forged[0], "Y", 1, MSG_NOSIGNAL) != 1)
                    return 5;
                start = forged[1];
            }
            verified_submission_v1::authorize_start(handle, std::stoi(argv[3]), start);
            std::cout << "parent start permission accepted" << std::endl;
            return (mode == "start_channel_missing" || mode == "start_channel_forged") ? 1 : 0;
        } catch (const std::exception& e) {
            std::cout << "rejection: " << e.what() << std::endl;
            return (mode == "start_channel_missing" || mode == "start_channel_forged") ? 0 : 1;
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
    adapters.launch_start = [&](int fd, int authority, int start) -> long {
        material = dup(fd);
        authority_fd = dup(authority);
        child = fork();
        if (child < 0)
            throw std::runtime_error("fork");
        if (!child) {
            close(barrier[1]);
            const auto a = std::to_string(material), b = std::to_string(authority_fd);
            const auto gate = std::to_string(barrier[0]);
            const auto channel = std::to_string(mode == "start_channel_missing" ? -1 : start);
            execl(argv[0],
                  argv[0],
                  "child",
                  a.c_str(),
                  b.c_str(),
                  mode.c_str(),
                  gate.c_str(),
                  channel.c_str(),
                  nullptr);
            _exit(127);
        }
        launched = true;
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
        if (lseek(material, 0, SEEK_SET) < 0)
            throw std::runtime_error("rewind");
        if (write(barrier[1], "x", 1) != 1)
            throw std::runtime_error("signal");
        wait_child();
    }
    if ((mode == "start_authorized_persisted" || mode == "start_authorized_ok")) {
        Store recovered(root);
        const auto state = recovered.reopen();
        const auto& attempt = state.at("attempt");
        if (!attempt.contains("start_authorized") || !attempt.at("start_authorized").as<bool>())
            throw std::runtime_error(
                "successful start has no durable start_authorized transaction");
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
