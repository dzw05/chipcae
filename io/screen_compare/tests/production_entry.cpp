#include "../internal/result_source.hpp"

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
    for (const auto* op : {"contract_vectors", "unknown_production_op"}) {
        for (bool recursive : {false, true}) {
            auto fixtures = std::filesystem::path(argv[1]).parent_path();
            auto step = object({{"op", op},
                                {"case_file", (fixtures / "case-v3.json").string()},
                                {"vector_file", (fixtures / "section-6-1.json").string()}});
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
