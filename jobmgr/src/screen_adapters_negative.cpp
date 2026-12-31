// Synthetic negative checks for the internal production integration.
#include "screen_adapters.cpp"

#include <csignal>
#include <iostream>

int main(int argc, char** argv) {
    using namespace chipcae::screen;
    if (argc != 2)
        return 2;
    const std::string mode = argv[1];
    auto root =
        std::filesystem::temp_directory_path() / ("screen-negative-" + std::to_string(getpid()));
    std::filesystem::create_directories(root / "objects" / "run");
    Json a = Json::object();
    a["run_id"] = "run";
    a["case_sha256"] = std::string(64, '0');
    if (mode == "authorization") {
        const int rc = native_worker(root);
        std::cout << "worker raw rc=" << rc << '\n';
        std::filesystem::remove_all(root);
        return rc == 1 ? 0 : 1;
    }
    if (mode == "digest") {
        std::ofstream(root / "objects" / "run" / "case.json") << "{}";
        try {
            production_adapters(root).verify_result(a, Json::object());
        } catch (const std::exception& e) {
            std::cout << "rejected: " << e.what() << '\n';
            std::filesystem::remove_all(root);
            return 0;
        }
        return 1;
    }
    ParentObservation parent;
    parent.start = std::chrono::steady_clock::now();
    prctl(PR_SET_CHILD_SUBREAPER, 1);
    parent.pid = fork();
    if (parent.pid == 0) {
        if (mode == "abnormal")
            raise(SIGKILL);
        if (fork() == 0) {
            sleep(1);
            _exit(0);
        }
        _exit(0);
    }
    a["pid"] = parent.pid;
    if (mode == "abnormal" || mode == "tree") {
        waitpid(parent.pid, &parent.status, 0);
        parent.reaped = true;
    }
    const auto observed = parent.observe(root, a);
    if (mode == "abnormal") {
        const auto persisted = parse_strict(original(root, "objects/run/process-cost.json"));
        if (persisted.to_string() != observed.to_string() ||
            parent.observe(root, a).to_string() != observed.to_string() ||
            !persisted.contains("user_cpu_s") || !persisted.contains("system_cpu_s"))
            return 1;
        Json wrong = a;
        wrong["pid"] = -1;
        if (!parent.observe(root, wrong).empty())
            return 1;
    }
    std::cout << observed.to_string() << '\n';
    const bool rejected = mode == "abnormal" ? !observed.at("normal_exit").as<bool>()
                                             : !observed.at("tree_clean").as<bool>();
    if (!parent.reaped) {
        kill(parent.pid, SIGKILL);
        waitpid(parent.pid, &parent.status, 0);
    }
    if (mode == "tree")
        waitpid(-1, nullptr, 0);
    std::filesystem::remove_all(root);
    return rejected ? 0 : 1;
}
