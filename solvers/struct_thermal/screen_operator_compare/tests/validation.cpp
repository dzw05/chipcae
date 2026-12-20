#include "cases.hpp"
#include "check.hpp"
#include "vectors.hpp"

#include <fstream>

namespace acceptance {
namespace {
void gates(Suite& suite) {
    // checker-lock §2. Inspect each comparator separately from the overall
    // unsigned method status. A known violation takes precedence over missing locks.
    constexpr std::array labels{
        "original_relative", "max_cell_abs", "global_abs", "xmin", "xmax", "ymin", "ymax"};
    constexpr std::array thresholds{3e-10, 1e-8, 1e-9, 1e-9, 1e-9, 1e-9, 1e-9};
    for (std::size_t gate = 0; gate < labels.size(); ++gate) {
        for (int sign : {1, -1}) {
            if (gate == 0 && sign < 0)
                continue;
            suite.test(std::string(labels[gate]) + (sign > 0 ? " (+)" : " (-)"), [&] {
                const double t = thresholds[gate];
                const std::array inputs{std::nextafter(t, 0.), t, std::nextafter(t, INFINITY)};
                for (std::size_t i = 0; i < inputs.size(); ++i) {
                    GateInput input;
                    const auto value = sign * inputs[i];
                    if (gate == 0)
                        input.original_relative = value;
                    else if (gate == 1)
                        input.cell_W = value;
                    else if (gate == 2)
                        input.global_W = value;
                    else
                        input.sides_W[gate - 3] = value;
                    const auto got = subject::assess(input);
                    const std::array decisions{got.residual,
                                               got.cell,
                                               got.global,
                                               got.sides[0],
                                               got.sides[1],
                                               got.sides[2],
                                               got.sides[3]};
                    const bool pass = i == 0 || (gate == 0 && i == 1);
                    require(decisions[gate] == (pass ? "PASS" : "FAIL"),
                            std::string("wrong gate decision at ") +
                                std::array{"lower", "equal", "upper"}[i]);
                    require(got.overall == (pass ? "UNVERIFIED" : "FAIL"),
                            "wrong failure precedence");
                }
            });
        }
    }
    suite.test("opposite adiabatic sides cannot cancel", [] {
        GateInput input;
        input.sides_W = {2e-9, -2e-9, 0, 0};
        const auto got = subject::assess(input);
        require(got.sides[0] == "FAIL" && got.sides[1] == "FAIL" && got.overall == "FAIL",
                "both sides must fail");
    });
    suite.test("missing side is not zero", [] {
        GateInput input;
        input.sides_W[2].reset();
        const auto got = subject::assess(input);
        require(got.sides[2] == "UNVERIFIED" && got.overall == "UNVERIFIED",
                "missing side was accepted");
    });
    suite.test("native failure at residual equality", [] {
        GateInput input;
        input.original_relative = 3e-10;
        input.native_converged = false;
        const auto got = subject::assess(input);
        require(got.residual == "PASS" && got.native == "FAIL" && got.overall == "FAIL",
                "native exit must remain a failure");
    });
}

void reject_invalid_plans(Suite& suite) {
    const auto invalid = [&](const char* name,
                             auto mutate,
                             std::string_view expected = "INPUT_INVALID") {
        suite.test(name, [&] {
            auto plan = two_cells();
            mutate(plan);
            const auto result = subject::compare(plan);
            require(result.status == expected && result.matched.empty() && result.optimized.empty(),
                    "invalid request must be rejected before comparison");
        });
    };
    invalid("missing method", [](Plan& p) { p.method.clear(); });
    invalid("case-sensitive method", [](Plan& p) { p.method = "CC_struct_tpfa/1"; }, "UNSUPPORTED");
    invalid(
        "HMM cannot substitute for a structured mode",
        [](Plan& p) { p.method = "fvm_hmm_face/1"; },
        "UNSUPPORTED");
    invalid("repeated coordinate", [](Plan& p) { p.grid.axes_m[2][1] = 0; });
    invalid("descending axis", [](Plan& p) { p.grid.axes_m[0][1] = -1; });
    invalid("nonfinite axis", [](Plan& p) { p.grid.axes_m[1][1] = INFINITY; });
    invalid("NaN vector", [](Plan& p) { p.probes[0][0] = NAN; });
    invalid("infinite material", [](Plan& p) { p.grid.k_W_mK[0][1] = INFINITY; });
    invalid("wrong field length", [](Plan& p) { p.probes[0].pop_back(); });
    invalid("empty probe list", [](Plan& p) { p.probes.clear(); });
    invalid("no timing scenario", [](Plan& p) { p.scenario.clear(); });
    suite.test("overflow before allocation", [] {
        const auto mapping =
            subject::indices(std::numeric_limits<std::size_t>::max() / 2 + 1, 2, 4);
        require(mapping.status == "INPUT_INVALID" && mapping.forward.empty() &&
                    mapping.inverse.empty(),
                "cell count overflow not rejected");
    });
}

void indexing(Suite& suite) {
    suite.test("non-square-index 2x3x4", [] {
        const auto m = subject::indices(2, 3, 4);
        require(m.status == "OK" && m.forward.size() == 24 && m.inverse.size() == 24,
                "missing 24-cell permutation");
        for (std::size_t i = 0; i < 24; ++i) {
            require(m.forward[i] == fixtures::prototype_of_cv[i], "wrong CV to prototype mapping");
            require(m.inverse[i] == fixtures::cv_of_prototype[i], "wrong prototype to CV mapping");
            require(m.inverse.at(m.forward[i]) == i && m.forward.at(m.inverse[i]) == i,
                    "permutations do not round trip");
        }
    });
}

void locks(Suite& suite) {
    // Frozen evidence digests are NOT signed locks. The HMM list cannot
    // serve as independent verification of the structured list.
    const std::string structured =
        "b3018a272d53166f90fbb9db0cbfbfb49ccef54219e8d8454852cc1cf5f5b74f";
    const std::string hmm = "e014fd5753cc87ce44fed7736dc09fdbaee22ca8dab5faf3d75cd574fb3f44f3";
    const auto denied = [&](const char* name, std::string_view solver, std::string_view verifier) {
        suite.test(name, [&] {
            const auto result = subject::dispatch(solver, verifier);
            require(result.status == "UNSUPPORTED" && result.launches == 0,
                    "dispatch must be refused");
            require(result.executable_version.empty() && result.eligible == false &&
                        result.screen_sources == "UNVERIFIED",
                    "unlocked capability or eligibility");
        });
    };
    denied("absent checker lock", "", "");
    denied("solver-only evidence", structured, "");
    denied("mismatched method locks", structured, hmm);
    denied("same unsigned list is insufficient", structured, structured);
}

void serialization(Suite& suite) {
    suite.test("binary64 round trip", [] {
        const Field values = {0.,
                              -0.,
                              std::nextafter(1., 2.),
                              std::numeric_limits<double>::denorm_min(),
                              std::numeric_limits<double>::max()};
        const std::filesystem::path path = "auxiliary.f8";
        std::filesystem::remove(path);
        require(subject::write_f8(path, values) == "OK" &&
                    std::filesystem::file_size(path) == values.size() * sizeof(double),
                "missing f8 bytes");
        const auto copy = subject::read_f8(path);
        require(std::ranges::equal(values, copy, same_bits), "auxiliary f8 bit pattern changed");
    });
    suite.test("output path is a file", [] {
        std::ofstream marker("regular-file");
        require(marker.good(), "cannot create negative output fixture");
        marker.close();
        require(subject::write_f8("regular-file/output.f8", {1.}) == "IO_ERROR",
                "failed output must be reported");
    });
}
} // namespace

void validation(Suite& suite) {
    indexing(suite);
    for (const auto& item : fixtures::cases) {
        suite.test(item.name, [&] {
            require(subject::validate_case(item.json) == item.expected,
                    std::string("expected case validation ") + item.expected);
        });
    }
    reject_invalid_plans(suite);
    gates(suite);
    locks(suite);
    serialization(suite);
}
} // namespace acceptance
