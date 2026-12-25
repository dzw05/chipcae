#include "adapter.hpp"

#include <iostream>
#include <poll.h>
#include <sys/socket.h>
using namespace chipcae::screen;
namespace {
void require(bool ok, const std::string& what) {
    if (!ok)
        throw std::runtime_error(what);
}
char receive(int fd) {
    pollfd p{fd, POLLIN, 0};
    require(poll(&p, 1, 2000) == 1, "bounded receive timed out");
    char c = 0;
    const auto n = read(fd, &c, 1);
    require(n >= 0, "read failed");
    return n == 1 ? c : 'N';
}
void signal(int fd, char c) {
    require(write(fd, &c, 1) == 1, "signal failed");
}
} // namespace
int main(int argc, char** argv) try {
    if (argc == 5 && std::string_view(argv[1]) == "child") {
        const int gate = std::stoi(argv[2]), result = std::stoi(argv[3]);
        const int start = std::stoi(argv[4]);
        receive(gate);
        const auto sent = send(start, "S", 1, MSG_NOSIGNAL);
        const char answer = sent == 1 ? receive(start) : 'N';
        if (answer == 'Y' && send(start, "S", 1, MSG_NOSIGNAL) == 1) {
            pollfd duplicate{start, POLLIN, 0};
            const auto ready = poll(&duplicate, 1, 100);
            require(ready >= 0, "duplicate poll failed");
            if (ready == 1)
                require(receive(start) != 'Y', "double start authorization");
        }
        signal(result, answer);
        // Stay alive until the parent has inspected the persisted identity and raced replacement.
        receive(gate);
        return 0;
    }
    require(argc == 2, "mode required");
    const std::string mode = argv[1];
    unsigned starts = 0, replacements = 0, inconsistent = 0;
    const int rounds = mode == "race" ? 200 : 1;
    for (int round = 0; round < rounds; ++round) {
        alarm(5); // Bound each round, including destructor join.
        auto root =
            std::filesystem::temp_directory_path() / ("iso-race-" + chipcae::jobmgr::make_run_id());
        test::Factory factory;
        factory.root = root;
        factory.controls["signed_fixture"] = "independent-test-double";
        auto adapters = factory.adapters();
        const auto launch = adapters.launch;
        const auto verify_start = adapters.verify_start;
        // Synthetic completion only frees the old resource for formal replacement.
        // Start authorization itself still uses the real exec PID and kernel credentials.
        adapters.verify_start = [verify_start](const Json& attempt, const Json& event) {
            auto proof = verify_start(attempt, event);
            if (!proof.contains("start_bytes"))
                return proof;
            auto start = parse_strict(text(proof, "start_bytes"));
            auto confirmation = parse_strict(text(proof, "confirmation_bytes"));
            start["pid"] = attempt.at("pid");
            confirmation["pid"] = attempt.at("pid");
            proof["start_bytes"] = canonical(start);
            confirmation["start_sha256"] = chipcae::jobmgr::sha256_hex(text(proof, "start_bytes"));
            proof["confirmation_bytes"] = canonical(confirmation);
            return proof;
        };
        int gate[2], result[2];
        require(pipe(gate) == 0 && pipe(result) == 0, "pipe");
        pid_t child = -1;
        bool first = true;
        char answer = 0;
        adapters.launch_start = [&](int fd, int, int start) -> long {
            if (!first) {
                std::string raw;
                char b[4096];
                lseek(fd, 0, SEEK_SET);
                for (ssize_t n; (n = read(fd, b, sizeof b)) > 0;)
                    raw.append(b, static_cast<std::size_t>(n));
                return launch(parse_strict(raw));
            }
            first = false;
            // Keep the existing synthetic result/resource lifecycle while the real exec child
            // independently owns the kernel-credential start channel.
            std::string raw;
            char buffer[4096];
            lseek(fd, 0, SEEK_SET);
            for (ssize_t n; (n = read(fd, buffer, sizeof buffer)) > 0;)
                raw.append(buffer, static_cast<std::size_t>(n));
            launch(parse_strict(raw));
            child = fork();
            require(child >= 0, "fork");
            if (!child) {
                close(result[0]);
                close(gate[1]);
                auto a = std::to_string(gate[0]), b = std::to_string(result[1]),
                     c = std::to_string(start);
                execl(argv[0], argv[0], "child", a.c_str(), b.c_str(), c.c_str(), nullptr);
                _exit(127);
            }
            if (mode == "early" || mode == "try_lock") {
                signal(gate[1], 'x');
                answer = receive(result[0]);
            }
            return child;
        };
        {
            auto ledger = std::make_unique<Ledger>(root, adapters);
            auto command = [&](const std::string& suffix) {
                auto c = factory.vectors.at("submit_without_case");
                c["case"] = parse_strict(
                    test::bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "case-v3.json"));
                c["design_id"] = "race-" + suffix;
                c["request_id"] = "submit-" + suffix;
                auto p = c;
                p["op"] = "preview";
                p["request_id"] = "preview-" + suffix;
                p.erase("preview_sha256");
                auto plan = ledger->handle(factory.prepare(p.to_string(), *ledger));
                require(plan.contains("preview_sha256"), plan.to_string());
                c["preview_sha256"] = plan.at("preview_sha256");
                return c;
            };
            auto a = command("A");
            auto reply = ledger->handle(factory.prepare(a.to_string(), *ledger));
            require(text(reply, "status") == "accepted", reply.to_string());
            if (mode == "destructor") {
                // Worker is blocked in recvmsg; destructor must wake and join it.
                ledger.reset();
                signal(gate[1], 'x');
                answer = receive(result[0]);
                require(answer == 'N', "destroyed ledger allowed start");
            } else if (mode != "race") {
                require(answer == 'N', "early/locked request allowed");
            } else {
                ledger->poll(Json::object());
                factory.finish(ledger->observe().at("attempt"));
                Json event = Json::object();
                event["exited"] = true;
                auto finished = ledger->poll(event);
                require(finished.contains("busy") && !finished.at("busy").as<bool>(),
                        finished.to_string());
                auto b = command("B");
                auto prepared = factory.prepare(b.to_string(), *ledger);
                // First two rounds force both legal orders; all others release at the race
                // boundary.
                if (round != 1)
                    signal(gate[1], 'x');
                if (round == 0)
                    answer = receive(result[0]);
                reply = ledger->handle(prepared);
                if (round == 1)
                    signal(gate[1], 'x');
                if (round != 0)
                    answer = receive(result[0]);
                const bool replaced = text(reply, "status") == "accepted";
                const bool started = answer == 'Y';
                starts += started;
                replacements += replaced;
                bool valid = started != replaced;
                if (started && !replaced)
                    valid = valid && reply.to_string().find("BUSY") != std::string::npos;
                auto state = ledger->observe();
                if (started)
                    valid = valid && state.at("attempt").contains("start_authorized");
                if (!valid)
                    ++inconsistent;
            }
            signal(gate[1], 'q');
            int status = 0;
            require(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
                        WEXITSTATUS(status) == 0,
                    "child failed");
        }
        // reopen validates every sequence, previous hash and state hash, not just the tail.
        {
            Store store(root);
            require(!store.reopen().empty(), "empty recovered chain");
        }
        for (int fd : {gate[0], gate[1], result[0], result[1]})
            close(fd);
        std::filesystem::remove_all(root);
        alarm(0);
    }
    std::cout << "rounds=" << rounds << " start_wins=" << starts
              << " supersede_wins=" << replacements << " inconsistent=" << inconsistent
              << std::endl;
    require(inconsistent == 0, "exclusive start/replacement invariant violated");
    if (mode == "race")
        require(starts && replacements, "both orders required");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
