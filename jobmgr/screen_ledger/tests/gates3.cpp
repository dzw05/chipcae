#include "native.hpp"
#include "screen_adapters.hpp"
#include "sha256_stream.hpp"

#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
using namespace chipcae::screen;
// Test-only link substitutes: no solver, signatures or production authority.
namespace chipcae::screen::native_v1 {
std::string capabilities() {
    return R"({"dispatchable":false,"error":"UNSUPPORTED"})";
}
bool execute_preparation(const std::filesystem::path&, const Preparation&) {
    return false;
}
} // namespace chipcae::screen::native_v1
// Baseline fallback keeps the red suite executable before configuration is added.
template <class Path>
Adapters configured(const Path& store, const Path& original) {
    if constexpr (requires { production_adapters(store, original); })
        return production_adapters(store, original);
    else
        return production_adapters(store);
}
int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "valid";
    const auto root =
        std::filesystem::temp_directory_path() / ("test-only-gates3-" + std::to_string(getpid()));
    std::filesystem::create_directories(root / "sha256");
    try {
        const std::string bytes =
            mode == "oversize" ? std::string(1048577, 'x') : "test-only original";
        chipcae::jobmgr::detail::Sha256 digest;
        digest.update(bytes);
        const auto hash = digest.hex_final();
        const auto file = root / "sha256" / hash;
        {
            std::ofstream out(file);
            out << (mode == "mismatch" ? "changed" : bytes);
        }
        if (mode == "fifo") {
            // Review MUST-1: a FIFO at the original's path must be rejected, not block open().
            std::filesystem::remove(file);
            if (::mkfifo(file.c_str(), 0600) != 0)
                throw std::runtime_error("mkfifo failed");
            ::alarm(5); // a blocking open never returns; SIGALRM turns the hang into a red failure
        }
        if (mode == "symlink") {
            std::filesystem::rename(file, root / "original");
            std::filesystem::create_symlink(root / "original", file);
        }
        auto adapters = configured(root / "unused-store",
                                   mode == "unconfigured" ? std::filesystem::path{} : root);
        Json command = Json::object();
        command["source_hash"] = mode == "invalid" ? "../escape" : hash;
        std::string expected;
        if (mode == "mismatch" || mode == "symlink" || mode == "fifo")
            expected = "INTEGRITY_FAILED";
        if (mode == "oversize")
            expected = "BUDGET_EXCEEDED";
        if (mode == "unconfigured")
            expected = "UNSUPPORTED";
        if (mode == "invalid")
            expected = "INPUT_INVALID";
        try {
            const auto result = adapters.source(command);
            if (!expected.empty() || text(result, "source_hash") != hash ||
                result.at("input_bytes").as<std::size_t>() != bytes.size())
                throw std::runtime_error("source result mismatch");
        } catch (const Rejection& error) {
            if (error.code != expected)
                throw;
        }
        ::alarm(0); // cancel the fifo watchdog once source() has returned
        if (adapters.plan)
            throw std::runtime_error("planner unexpectedly installed");
        if (!adapters.validate)
            throw std::runtime_error("validator missing");
        std::filesystem::remove_all(root);
        std::cout << mode << " PASS\n";
    } catch (const std::exception& error) {
        std::cerr << mode << ": " << error.what() << '\n';
        std::filesystem::remove_all(root);
        return 1;
    }
}
