#include "native.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>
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
        auto good = input("good");
        expect(execute_preparation(good, p), "real product solve");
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
            expect(!execute_preparation(d, p), "Reader rejects invalid input");
            expect(!fs::exists(d / "native-start.json") && !fs::exists(d / "native-start.synced"),
                   "no start before Reader validation");
            expect(fs::exists(d / "failure.json"), "structured rejection");
        }
        expect(!execute_preparation(good, p), "duplicate claim");
        for (const char* file : {"native-start.json", "native-start.synced", "receipt.json"}) {
            auto d = input(file);
            std::ofstream(d / file) << "preserve";
            expect(!execute_preparation(d, p), "existing file rejects");
            expect(read(d / file) == "preserve", "no overwrite");
        }
        for (const char* point : {"native-start.json:file_fsync",
                                  "native-start.json:directory_fsync",
                                  "native-start.synced:file_fsync",
                                  "native-start.synced:directory_fsync"}) {
            auto d = input(point);
            p.persistence_checkpoint = [point](const std::string& stage) {
                if (stage == point)
                    throw std::runtime_error("injected sync failure");
            };
            expect(!execute_preparation(d, p), "sync must fail closed");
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
