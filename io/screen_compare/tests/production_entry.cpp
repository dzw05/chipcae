#include "../internal/result_source.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
using namespace chipcae::screen_compare::internal;
class RejectingSource final : public ResultSource {
    Json snapshot_;

public:
    explicit RejectingSource(Value v) : snapshot_(std::move(v)) {}
    const Json& snapshot() const override { return snapshot_; }
    Json resolve(std::string_view, std::string_view side) const override {
        fail("REFERENCE_MISSING", "/" + std::string(side), "published result unavailable");
    }
};
int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    std::ifstream f(argv[1]);
    const std::string raw{std::istreambuf_iterator<char>(f), {}};
    auto req = parse(raw).at(0).at("request");
    RejectingSource source(req.at("source"));
    int failures = 0;
    for (const auto* op : {"validate_source",
                           "layer_verdicts",
                           "index_adapter_test_only",
                           "contract_vectors",
                           "unknown_production_op"}) {
        for (bool recursive : {false, true}) {
            auto fixtures = std::filesystem::path(argv[1]).parent_path();
            auto step = object({{"op", op},
                                {"case_file", (fixtures / "case-v3.json").string()},
                                {"vector_file", (fixtures / "section-6-1.json").string()}});
            step["evidence"] = object({});
            step["input"] = object({{"nx", 1}, {"ny", 1}, {"nz", 1}});
            auto input = recursive ? object({{"op", "scenario"}, {"steps", array({step})}}) : step;
            try {
                run_request(input, source);
                std::cerr << "FAIL: accepted " << op << " recursive=" << recursive << '\n';
                ++failures;
            } catch (const Diagnostic& e) {
                if (e.code != "UNSUPPORTED" || e.pointer != "/op") {
                    std::cerr << "FAIL: wrong rejection for " << op << '\n';
                    ++failures;
                } else {
                    std::cout << "PASS: rejected " << op << " recursive=" << recursive << '\n';
                }
            }
        }
    }
    const auto work =
        std::filesystem::temp_directory_path() /
        ("arch1-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(work);
    for (auto id : {"R01", "R02"})
        std::ofstream(work / (std::string(id) + ".bin")) << "abc";
    Json snapshot(req.at("source"));
    SyntheticSource valid(snapshot, work);
    // Prove the first step can persist, then use fresh output directories for the negatives.
    req["output_dir"] = (work / "control").string();
    run_request(req, valid);
    for (bool nested : {false, true}) {
        const auto output = work / (nested ? "nested" : "flat");
        auto bad = object({{"op", "validate_source"}});
        if (nested)
            bad = object({{"op", "scenario"}, {"steps", array({bad})}});
        auto scenario = object({{"op", "scenario"},
                                {"workspace", work.string()},
                                {"output_dir", output.string()},
                                {"steps", array({req, bad})}});
        bool rejected = false;
        try {
            run_request(scenario, valid);
        } catch (const Diagnostic& e) {
            rejected = e.code == "UNSUPPORTED";
        }
        const bool clean = !std::filesystem::exists(output) || std::filesystem::is_empty(output);
        std::cout << (rejected && clean ? "PASS" : "FAIL")
                  << ": compare then validate_source nested=" << nested << " rejected=" << rejected
                  << " no_writes=" << clean << '\n';
        failures += !(rejected && clean);
    }
    std::filesystem::remove_all(work);
    if (failures)
        return 5;
    // A valid request-contained synthetic source must never rescue production failure.
    for (bool recursive : {false, true}) {
        auto input = recursive ? object({{"op", "scenario"}, {"steps", array({req})}}) : req;
        try {
            run_request(input, source);
            return 3;
        } catch (const Diagnostic& e) {
            if (e.code != "REFERENCE_MISSING" || e.pointer != "/left")
                return 4;
        }
        std::cout << "PASS: "
                  << (recursive ? "recursive source propagation" : "no synthetic fallback") << '\n';
    }
}
