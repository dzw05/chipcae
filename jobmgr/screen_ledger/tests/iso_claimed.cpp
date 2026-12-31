#include "adapter.hpp"
#include "iso_control_noledger.hpp"
#include "verified_submission_v1.hpp"

#include <iostream>
#include <optional>
using namespace chipcae::screen;
int main(int argc, char** argv) try {
    if (argc != 2)
        return 2;
    const std::string mode = argv[1];
    auto root =
        std::filesystem::temp_directory_path() / ("iso-life-" + chipcae::jobmgr::make_run_id());
    test::Factory factory;
    factory.root = root;
    factory.controls["signed_fixture"] = "independent-test-double";
    auto adapters = factory.adapters();
    const auto launch = adapters.launch;
    std::optional<verified_submission_v1::VerifiedSubmission> claimed;
    int old = -1, gate[2];
    if (pipe(gate))
        throw std::runtime_error("pipe");
    pid_t child = -1;
    adapters.launch_verified = [&](int fd, int authority) -> long {
        if (old < 0) {
            old = dup(fd);
            claimed = verified_submission_v1::receive(fd, authority);
            if (lseek(fd, 0, SEEK_SET) < 0)
                throw std::runtime_error("rewind");
            std::string raw;
            char buf[4096];
            for (ssize_t n; (n = read(fd, buf, sizeof(buf))) > 0;)
                raw.append(buf, static_cast<std::size_t>(n));
            return launch(parse_strict(raw));
        }
        child = fork();
        if (child < 0)
            throw std::runtime_error("fork");
        if (!child) {
            char token;
            if (read(gate[0], &token, 1) != 1)
                _exit(3);
            try {
                const bool successor = mode == "claimed_ok";
                const int input = successor ? fd : old;
                if (lseek(input, 0, SEEK_SET) < 0)
                    _exit(4);
                if (!iso_control_noledger(input))
                    _exit(5);
                std::cout << mode << ": control without current-attempt/start check ALLOW"
                          << std::endl;
                if (lseek(input, 0, SEEK_SET) < 0)
                    _exit(6);
                try {
                    auto h =
                        successor ? verified_submission_v1::receive(input, authority) : *claimed;
                    verified_submission_v1::authorize_start(h, authority);
                    std::cout << "production ALLOW" << std::endl;
                    _exit(successor ? 0 : 7);
                } catch (const std::exception& e) {
                    std::cout << "production DENY: " << e.what() << std::endl;
                    _exit(successor ? 8 : 0);
                }
            } catch (...) {
                _exit(9);
            }
        }
        return child;
    };
    {
        Ledger ledger(root, adapters);
        auto submit = [&](const std::string& suffix) {
            auto c = factory.vectors.at("submit_without_case");
            c["case"] = parse_strict(
                test::bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "case-v3.json"));
            c["design_id"] = "life-design-" + suffix;
            c["request_id"] = "life-submit-" + suffix;
            auto preview = c;
            preview["op"] = "preview";
            preview["request_id"] = "life-preview-" + suffix;
            preview.erase("preview_sha256");
            auto plan = ledger.handle(factory.prepare(preview.to_string(), ledger));
            if (!plan.contains("preview_sha256"))
                throw std::runtime_error(plan.to_string());
            c["preview_sha256"] = plan.at("preview_sha256");
            auto reply = ledger.handle(factory.prepare(c.to_string(), ledger));
            if (text(reply, "status") != "accepted")
                throw std::runtime_error(reply.to_string());
        };
        submit("A");
        ledger.poll(Json::object());
        const auto a = ledger.observe().at("attempt");
        factory.finish(a);
        Json event = Json::object();
        event["receipt"] = true;
        const auto result = ledger.poll(event);
        if (!result.contains("result_id"))
            throw std::runtime_error(result.to_string());
        submit("B");
        const auto state = ledger.observe();
        if (state.at("attempt").at("attempt_no").as<int>() != 2 ||
            !state.at("attempts").contains(text(a, "attempt_id")))
            throw std::runtime_error("successor not archived");
        if (write(gate[1], "x", 1) != 1)
            throw std::runtime_error("gate");
        int status;
        if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status))
            throw std::runtime_error("lifecycle verifier failed");
    }
    close(old);
    close(gate[0]);
    close(gate[1]);
    std::filesystem::remove_all(root);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
