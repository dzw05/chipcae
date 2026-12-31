#include "native.hpp"

#include <algorithm>
#include <chipcae/io/file_sha256.hpp>
#include <cmath>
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
    const auto root = fs::temp_directory_path() / ("native-no-reread-" + std::to_string(getpid()));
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

        const auto original_binding = p.binding_json;
        auto a = input("A");
        auto b = input("B");
        const auto original = read(a / "input.native");
        expect(read(b / "input.native") == original, "identical fixture bytes");
        p.binding_json = binding(original_binding, a / "input.native");
        std::cout << "fixture binding before readonly: " << p.binding_json << std::endl;
        for (const auto& d : {a, b})
            fs::permissions(d / "input.native", fs::perms::owner_read, fs::perm_options::replace);
        expect(isolated_execute(a, p), "A real solve");
        const auto csv = read(a / "artifacts/dies.csv");
        // Same analytic expectations as the aggregate; product.py near() tolerances.
        for (const auto& [id, expected] : {std::pair{"A", 304.75}, {"B", 300.25}}) {
            const auto pos = csv.find(std::string(id) + ",");
            expect(pos != std::string::npos, "die present");
            const double peak = std::stod(csv.substr(pos + 2));
            expect(std::abs(peak - expected) <= std::max(1e-10, 1e-12 * std::abs(expected)),
                   "analytic peak");
        }
        auto replacement = original;
        replacement.replace(replacement.find("1 18"), 4, "1 36");
        p.persistence_checkpoint = [&](const std::string& stage) {
            if (stage != "native-start.json:file_fsync")
                return;
            expect(read(b / "input.native") == original, "validated fixture unchanged");
            std::ofstream(b / "replacement") << replacement;
            fs::permissions(b / "replacement", fs::perms::owner_read, fs::perm_options::replace);
            fs::rename(b / "replacement", b / "input.native");
        };
        const bool accepted = isolated_execute(b, p);
        expect(read(b / "input.native") == replacement, "post-validation replacement reached");
        if (accepted) {
            expect(read(b / "artifacts/dies.csv") == csv, "B must preserve A CSV bytes");
            expect(read(b / "artifacts/field.native") == read(a / "artifacts/field.native"),
                   "B must preserve A field bytes");
        } else {
            expect(fs::exists(b / "failure.json"), "structured B rejection");
            expect(!fs::exists(b / "artifacts/field.native"), "rejection before solve");
        }
        expect(read(a / "input.native") == original, "A fixture remains immutable");
        std::cout << "A peaks 304.75 K / 300.25 K; B "
                  << (accepted ? "identical CSV and field" : "rejected") << std::endl;
        fs::remove_all(root);
    } catch (const std::exception& e) {
        std::cerr << e.what() << " evidence=" << root << '\n';
        return 1;
    }
}
