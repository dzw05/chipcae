#include "native.hpp"

#include <chipcae/io/file_sha256.hpp>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>
using namespace chipcae::screen::native_v1;
namespace fs = std::filesystem;
void expect(bool b, const char* message) {
    if (!b)
        throw std::runtime_error(message);
}
std::string read(const fs::path& p) {
    std::ifstream f(p);
    return {std::istreambuf_iterator<char>(f), {}};
}
bool isolated_execute(const fs::path& attempt, const Preparation& p) {
    // Product owns a per-call Kokkos ScopeGuard; isolate each invocation so a
    // finalized Kokkos runtime is never initialized again in the same process.
    auto child = ::fork();
    expect(child >= 0, "fork solve");
    if (child == 0)
        ::_exit(execute_preparation(attempt, p) ? 0 : 1);
    int status = 0;
    expect(::waitpid(child, &status, 0) == child, "wait solve");
    expect(WIFEXITED(status), "solve process terminated abnormally");
    return WEXITSTATUS(status) == 0;
}
std::string binding(const std::string& original, const fs::path& input) {
    auto result = original;
    auto bytes = read(input);
    chipcae::io::file_sha256_detail::Sha256 digest;
    digest.update(bytes.data(), bytes.size());
    result.replace(result.find("synthetic"), 9, digest.hex_final());
    return result;
}
int main() {
    const auto root = fs::temp_directory_path() / ("native-prep-" + std::to_string(getpid()));
    try {
        expect(fs::create_directory(root), "fresh root");
        Preparation p{
            R"({"schema":"screen/1","project_id":"P","task_id":"T","design_id":"D","request_id":"R","attempt_id":"A","attempt_no":1,"generation":"G","run_id":"run","input_hash":"synthetic","command_hash":"synthetic","process_instance":"ledger-instance","intent_sha256":"ledger-intent"})",
            {}};
        auto input = [&](const char* name) {
            auto d = root / name;
            fs::create_directory(d);
            // Deterministic three-cell analytic solution: peaks 304.75 and 300.25 K.
            std::ofstream(d / "input.native")
                << "3 1 1 0 1 2 3 0 1 0 1 scalar 1 1 1 1 0 0 0 0 0 0 0 300 300 2 1 0 0 0 1 1 1 18 "
                   "2 A 0 0 0 2 1 1 1 B 2 0 0 3 1 1 2";
            return d;
        };
        expect(capabilities().find("\"dispatchable\":false") != std::string::npos,
               "no lock dispatch");
        expect(!execute(root), "production must reject");
        const auto original_binding = p.binding_json;
        auto good = input("good");
        p.binding_json = binding(original_binding, good / "input.native");
        expect(isolated_execute(good, p), "real product solve");
        expect(read(good / "receipt.json").find("\"native_calls\":1") != std::string::npos,
               "single call");
        expect(read(good / "artifacts/dies.csv").find("A,304.75") != std::string::npos,
               "analytic peak A");
        expect(read(good / "artifacts/dies.csv").find("B,300.25") != std::string::npos,
               "analytic peak B");
        expect(read(good / "native-start.json").find("ledger-instance") != std::string::npos,
               "ledger instance preserved");
        expect(read(good / "native-start.synced").find("ledger-intent") != std::string::npos,
               "ledger intent preserved");
        for (const char* invalid : {"truncated", "trailing", "duplicate-die"}) {
            auto d = input(invalid);
            if (std::string(invalid) == "truncated")
                std::ofstream(d / "input.native") << "3 1";
            else if (std::string(invalid) == "trailing")
                std::ofstream(d / "input.native", std::ios::app) << " garbage";
            else {
                auto bytes = read(d / "input.native");
                bytes.replace(bytes.find("B 2"), 1, "A");
                std::ofstream(d / "input.native") << bytes;
            }
            p.binding_json = binding(original_binding, d / "input.native");
            expect(!isolated_execute(d, p), "Reader rejects invalid input");
            expect(!fs::exists(d / "native-start.json") && !fs::exists(d / "native-start.synced"),
                   "no start before Reader validation");
            expect(fs::exists(d / "failure.json"), "structured rejection");
        }
        for (const char* mutation : {"in-place", "replace-path"}) {
            auto d = input(mutation);
            p.binding_json = binding(original_binding, d / "input.native");
            const auto before = read(d / "input.native");
            p.persistence_checkpoint = [&](const std::string& stage) {
                if (stage != "native-start.json:file_fsync")
                    return;
                auto bytes = read(d / "input.native");
                bytes.replace(bytes.find("1 18"), 4, "1 36");
                if (std::string(mutation) == "in-place") {
                    std::fstream file(d / "input.native", std::ios::in | std::ios::out);
                    file << bytes;
                    file.flush();
                } else {
                    std::ofstream(d / "replacement") << bytes;
                    fs::rename(d / "replacement", d / "input.native");
                }
            };
            expect(isolated_execute(d, p), "snapshot solve after mutation");
            expect(read(d / "input.native") != before, "mutation checkpoint reached");
            expect(read(d / "artifacts/dies.csv") == read(good / "artifacts/dies.csv"),
                   "snapshot preserves original CSV");
            expect(read(d / "artifacts/field.native") == read(good / "artifacts/field.native"),
                   "snapshot preserves original field");
        }
        p.persistence_checkpoint = {};
        auto mismatch = input("hash-mismatch");
        p.binding_json = original_binding;
        expect(!isolated_execute(mismatch, p), "hash mismatch rejects");
        expect(!fs::exists(mismatch / "native-start.json") &&
                   !fs::exists(mismatch / "native-start.synced"),
               "no dual evidence on hash mismatch");
        for (const char* kind : {"symlink", "directory", "oversized"}) {
            auto d = input(kind);
            p.binding_json = binding(original_binding, d / "input.native");
            if (std::string(kind) == "symlink") {
                fs::rename(d / "input.native", d / "target");
                fs::create_symlink("target", d / "input.native");
            } else if (std::string(kind) == "directory") {
                fs::remove(d / "input.native");
                fs::create_directory(d / "input.native");
            } else {
                fs::resize_file(d / "input.native", 512ULL * 1024 * 1024 + 1);
            }
            expect(!isolated_execute(d, p), "unsafe input rejects");
            expect(!fs::exists(d / "native-start.json") && !fs::exists(d / "native-start.synced"),
                   "no dual evidence on unsafe input");
        }
        expect(!isolated_execute(good, p), "duplicate claim");
        for (const char* file : {"native-start.json", "native-start.synced", "receipt.json"}) {
            auto d = input(file);
            std::ofstream(d / file) << "preserve";
            expect(!isolated_execute(d, p), "existing file rejects");
            expect(read(d / file) == "preserve", "no overwrite");
        }
        for (const char* point : {"native-start.json:file_fsync",
                                  "native-start.json:directory_fsync",
                                  "native-start.synced:file_fsync",
                                  "native-start.synced:directory_fsync"}) {
            auto d = input(point);
            p.binding_json = binding(original_binding, d / "input.native");
            p.persistence_checkpoint = [point](const std::string& stage) {
                if (stage == point)
                    throw std::runtime_error("injected sync failure");
            };
            expect(!isolated_execute(d, p), "sync must fail closed");
            expect(!fs::exists(d / "artifacts/field.native"),
                   "no numerical solve after sync failure");
        }
        std::cout << "preparation checks passed; "
                     "formal acceptance UNVERIFIED\n";
        fs::remove_all(root);
    } catch (const std::exception& e) {
        std::cerr << e.what() << " evidence=" << root << '\n';
        return 1;
    }
}
