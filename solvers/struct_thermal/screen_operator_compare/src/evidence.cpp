#include "backend_v1.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>
#include <stdexcept>

namespace chipcae::screen_compare::v1 {
namespace {
Evidence missing(std::string source, std::string why) {
    return {"UNVERIFIED", std::move(source), std::move(why), "Zhiwei", {}, {}};
}
const auto operator_rule =
    missing("c1218-ls-operators §2 / card-criteria-1220-1114.md",
            "11:14 Ax hard gate enforced; independent method signatures remain missing");
} // namespace

std::map<std::string, Evidence> evidence() {
    std::map<std::string, Evidence> items{
        {"operator_relative", operator_rule},
        {"device_relative",
         missing("I25 checker-lock §4", "CPU comparison only, no signed device criterion")},
        {"original_relative",
         missing("screen-checks-struct.json[124], checker-lock §2",
                 "native rule lacks independent method signatures")},
        {"checker_lock",
         missing("I25 v3.2 signoff 09:16, checker-lock §3", "no dual-signed method list")},
        {"real_board", missing("I25 vv-acceptance.md", "synthetic input only")},
        {"chain_rss", missing("I25 cards.md:231", "1M complete-chain measurement missing")},
        {"max_cell_abs", missing("screen-checks-struct.json[101]", "unsigned native audit")},
        {"native_convergence",
         missing("screen-checks-struct.json[122,123]", "unsigned PCG checker")},
        {"field", missing("checker-lock §2", "temperature and recovered flux criteria unsigned")},
        {"source", missing("checker-lock §5.1", "power and moment tolerances unsigned")}};
    // Zero-based checks[] positions in the unsigned structured list.
    const auto pending = [&](std::string key, int index, std::string reason) {
        items[key] =
            missing("screen-checks-struct.json[" + std::to_string(index) + "]", std::move(reason));
    };
    int position = 9;
    for (auto key : {"lock", "method", "operator", "preview", "sources"})
        pending(std::string("binding/") + key,
                position++,
                "synthetic replay only, product binding unsigned");
    pending("capacity/cells", 14, "no signed capability and reservation limit");
    for (auto key :
         {"cost", "coverage", "increment", "interface", "joint", "local_global", "mapping", "mesh"})
        pending(
            std::string("comparison/") + key, ++position, "no signed engineering comparison rule");
    pending("face/hi", 41, "independent high-side error criterion missing");
    pending("performance/speed", 128, "no signed demo speed target");
    pending("power/background", 129, "no independent background power rule");
    pending("power/die", 130, "no independent die power rule");
    pending("power/spot", 133, "no independent spot power rule");
    pending("remainder/background", 138, "negative remainder and rounding policy unsigned");
    pending("temperature/absolute_K", 148, "outlet conversion checker missing");
    for (auto [kind, first] : {std::pair{"load_moment", 82}, std::pair{"moment", 104}}) {
        for (auto region : {"background", "die", "package", "projection", "spot"}) {
            for (auto axis : {"x", "y", "z"}) {
                if (std::string_view(region) != "projection")
                    pending(std::string(kind) + "/" + region + "/" + axis,
                            first,
                            "moment comparison lacks a signed rule");
                ++first;
            }
        }
    }
    for (auto mode : modes)
        items[std::string("optimized/") + mode] = missing(
            "N1 Options / multigrid.cpp:308-347", "no independently selectable optimized PC");
    auto conflict =
        [&](std::string key, std::string index, std::string code, std::string contract) {
            items[key] = {"CONFLICT",
                          "screen-checks-struct.json[" + index +
                              "] vs I25 checker-lock §§2,4 / audit-data §5.2",
                          "09:14 ruling requires independent resolution",
                          "Zhiwei",
                          std::move(code),
                          std::move(contract)};
        };
    int index = 0;
    for (auto side : {"xmax", "xmin", "ymax", "ymin"})
        conflict(
            std::string("adiabatic_abs/") + side, std::to_string(index++), "<=1e-12 W", "<1e-9 W");
    conflict("global_abs",
             "66",
             "abs(external-injected)<1e-9 W and abs(injected-input)<1e-9 W",
             "abs(external-input)<1e-9 W");
    index = 23;
    for (auto axis : {"x", "y", "z"})
        conflict(std::string("conductance/") + axis,
                 std::to_string(index++),
                 "abs(error)<=1e-12 W/K, Robin in gz",
                 "exact absent neighbor zero, separate boundary");
    conflict("affine/general", "5", "diag3 only <=1e-9", "general nonzero <=1e-6");
    conflict("affine/near_zero", "6", "exact zero reference <1e-9 W", "near zero <=1e-10 W");
    conflict("iterations/anisotropy",
             "69",
             "growth <=1.5 vs scan minimum",
             "growth <=1.5 vs fixed baseline");
    conflict("iterations/aspect",
             "71",
             "growth <=1.5 vs scan minimum",
             "growth <=1.5 vs fixed baseline");
    return items;
}

Decision assess(const GateInput& g) {
    Decision out;
    out.overall = "UNVERIFIED";
    auto gate = [&](bool ok) {
        if (!ok)
            out.overall = "FAIL";
        return ok ? "PASS" : "FAIL";
    };
    out.native = gate(g.native_converged);
    out.residual = gate(g.original_relative >= 0 && g.original_relative <= 3e-10);
    out.cell = gate(std::abs(g.cell_W) < 1e-8);
    out.global = gate(std::abs(g.global_W) < 1e-9);
    for (std::size_t i = 0; i < 4; ++i)
        out.sides[i] = g.sides_W[i] ? gate(std::abs(*g.sides_W[i]) < 1e-9) : "UNVERIFIED";
    return out;
}

Dispatch dispatch(std::string_view, std::string_view) {
    // There is no signed capability in this leaf. No string pair (even
    // equal hashes of the draft) can authenticate method signatures.
    return {"UNSUPPORTED", "", "UNVERIFIED", false, 0};
}

bool same(std::span<const double> a, std::span<const double> b) {
    return a.size() == b.size() &&
           (a.empty() || std::memcmp(a.data(), b.data(), a.size_bytes()) == 0);
}

Delta difference(std::span<const double> a, std::span<const double> b, std::string unit) {
    if (a.size() != b.size() || a.empty())
        throw std::invalid_argument("difference shape");
    double maximum = 0, distance = 0, base = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto error = std::abs(b[i] - a[i]);
        maximum = std::max(maximum, error);
        distance = std::hypot(distance, error);
        base = std::hypot(base, a[i]);
    }
    if (!std::isfinite(distance) || !std::isfinite(base))
        throw std::domain_error("difference overflow");
    Delta result{maximum, {}, !(base > 0), std::move(unit)};
    if (base > 0) {
        result.relative_l2 = distance / base;
        if (!std::isfinite(*result.relative_l2))
            throw std::domain_error("ratio overflow");
    }
    return result;
}
std::string_view ax_status(const Delta& d) {
    // Exact zero is required by the zero-denominator ruling, without epsilon.
    const bool pass = d.zero_denominator
                          ? d.max_abs == 0
                          : d.relative_l2 && *d.relative_l2 >= 0 && *d.relative_l2 <= 1e-12;
    return pass ? "PASS" : "FAIL";
}
Field uniform_probe(std::size_t cells) {
    // Use the top 53 bits explicitly for identical samples across standard libraries.
    std::mt19937_64 engine(probe_seed);
    Field x(cells);
    for (double& v : x)
        v = static_cast<double>(engine() >> 11) * 0x1p-52 - 1.;
    return x;
}

bool attainable(long double rho) {
    constexpr long double u = 0x1p-53L, gamma7 = 7 * u / (1 - 7 * u);
    return rho >= 0 && 2 * gamma7 * rho <= 1e-12L;
}

bool strict_residual(double relative) {
    return relative >= 0 && relative <= 1e-12;
}

OperatorCheck compare_ax(const Field& a, const Field& b) {
    if (a.empty() || a.size() != b.size())
        return {{}, 1e-12, operator_rule, false, "FAIL"};
    for (const auto* field : {&a, &b})
        for (double value : *field)
            if (!std::isfinite(value))
                return {{}, 1e-12, operator_rule, false, "FAIL"};
    auto delta = difference(a, b, "W");
    const auto status = ax_status(delta);
    return {std::move(delta), 1e-12, operator_rule, false, std::string(status)};
}
} // namespace chipcae::screen_compare::v1
