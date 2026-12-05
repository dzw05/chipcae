#include "result_mesh_convergence.hpp"

#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace chipcae::adapt;
using namespace chipcae::solve;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
void near(double actual, double expected, double tolerance, const std::string& message) {
    if (!std::isfinite(actual) || std::abs(actual - expected) > tolerance)
        std::cerr << std::setprecision(17) << message << ": actual=" << actual
                  << " expected=" << expected << " tolerance=" << tolerance << '\n';
    require(std::isfinite(actual) && std::abs(actual - expected) <= tolerance, message);
}
StopInput quadratic(double eta = 131.0 / 6400.0) {
    StopInput input;
    constexpr std::array q{11.0 / 4.0, 35.0 / 16.0, 131.0 / 64.0};
    constexpr std::array<std::size_t, kStopWindowLevels> counts{8, 64, 512};
    for (std::size_t level = 0; level < kStopWindowLevels; ++level) {
        LevelRecord record;
        record.qoi.fill(q[level]);
        record.counts.fill(counts[level]);
        input.history.push_back(record);
    }
    input.tol_rel = {0.01, 0.02, 0.05};
    input.dwr_eta.fill(eta);
    input.gci_policy.fill(GciPolicy{2.0, 0.1, 1e-12, 8.0});
    return input;
}
MeshConvergenceReport report(const StopInput& input) {
    const auto result = mesh_convergence_from_history(input);
    require(static_cast<bool>(result), "report must be available: " + result.error);
    return *result.value;
}
void closed(const MeshConvergenceReport& r, const std::string& reason) {
    require(!r.stop_verdict && r.terminal_failure, "invalid input must fail closed");
    require(r.reason == reason, "expected reason " + reason + ", got " + r.reason);
}
void invalid_without_frozen_reason(const StopInput& input) {
    const auto result = mesh_convergence_from_history(input);
    // Error wording for invalid policy/tolerance and out-of-window Q is not frozen.
    if (result) {
        require(result.value->terminal_failure && !result.value->stop_verdict,
                "invalid numerical input must fail closed");
    } else {
        require(!result.error.empty(), "invalid input must carry an error");
    }
}
void analytic_quadratic_order_and_richardson() {
    const auto input = quadratic();
    const auto r = report(input);
    // Diagnose the frozen upstream boundary without substituting its output for truth.
    const std::array q{11.0 / 4.0, 35.0 / 16.0, 131.0 / 64.0};
    const std::array<std::size_t, 3> counts{8, 64, 512};
    const auto upstream = gci(q, counts, 131.0 / 64.0, input.gci_policy[0]);
    require(static_cast<bool>(upstream), "direct upstream GCI must be available");
    if (std::abs(upstream.value->value - 15.0 / 524.0) > 1e-12 * (15.0 / 524.0))
        std::cerr << std::setprecision(17)
                  << "UPSTREAM adapt::gci: p=" << upstream.value->observed_order
                  << " safety_factor=" << upstream.value->safety_factor
                  << " gci=" << upstream.value->value
                  << " relative_error=" << std::abs(upstream.value->value / (15.0 / 524.0) - 1.0)
                  << '\n';
    for (std::size_t i = 0; i < kQoiCount; ++i) {
        const auto& door = r.doors[i];
        for (std::size_t j = 0; j < kStopWindowLevels; ++j) {
            near(door.q[j], input.history[j].qoi[i], 0.0, "preserve supplied Q");
            require(door.counts[j] == input.history[j].counts[i], "preserve counts");
        }
        require(door.observed_order && door.gci_fine, "quadratic needs order and GCI");
        near(*door.observed_order, 2.0, 1e-9, "quadratic observed order");
        const double rp = std::pow(2.0, *door.observed_order);
        const double extrapolated = (rp * door.q[2] - door.q[1]) / (rp - 1.0);
        near(extrapolated, 2.0, 2e-12, "Richardson reconstructs analytic value");
        near(*door.gci_fine, 15.0 / 524.0, 1e-12 * (15.0 / 524.0), "Celik GCI");
        require(!door.oscillatory, "quadratic is monotonic");
    }
}
void rho_is_eta_over_abs_q() {
    for (const auto& pair :
         {std::array{131.0 / 6400.0, 0.01}, std::array{3.0 / 256.0, 3.0 / 524.0}}) {
        auto input = quadratic(pair[0]);
        input.characteristic = {1e12, 1.0, 1.0, 1e12, 1.0, 1e12, 1.0};
        const auto r = report(input);
        for (const auto& door : r.doors) {
            require(door.eta && door.rho && door.gci_fine, "valid eta/rho/GCI present");
            near(*door.eta, pair[0], 0.0, "preserve eta");
            near(*door.rho, pair[1], 1e-14 * pair[1], "rho uses abs Q fine");
            near(*door.gci_fine,
                 15.0 / 524.0,
                 1e-12 * (15.0 / 524.0),
                 "characteristic scale cannot alter GCI");
        }
        // A negative fine Q must use the absolute denominator as well.
        for (auto& level : input.history)
            for (auto& value : level.qoi)
                value = -value;
        for (const auto& door : report(input).doors) {
            require(door.rho.has_value(), "negative Q has valid rho");
            near(*door.rho, pair[1], 1e-14 * pair[1], "negative Q absolute denominator");
        }
    }
}
void unequal_ratios_preserve_analytic_gci() {
    // Q=2+3h^2, h=N^(-1/3). Both unequal-ratio windows end at h=1/16,
    // so GCI=(5/4)*(3/256)/(515/256)=3/412, independently of the middle h.
    for (std::size_t middle : {std::size_t{64}, std::size_t{512}}) {
        for (const auto& policy : {GciPolicy{2.0, 0.1, 1e-12, 8.0},
                                   GciPolicy{2.0, 0.1, 1e-3, 8.0},
                                   GciPolicy{2.0, 0.1, 1e-12, 400.0}}) {
            auto input = quadratic();
            input.history[1].counts.fill(middle);
            input.history[1].qoi.fill(middle == 64 ? 35.0 / 16.0 : 131.0 / 64.0);
            input.history[2].counts.fill(4096);
            input.history[2].qoi.fill(515.0 / 256.0);
            input.gci_policy.fill(policy);
            const auto r = report(input);
            for (const auto& door : r.doors) {
                require(door.observed_order && door.gci_fine && !door.oscillatory,
                        "unequal refinement has a valid observed GCI");
                near(*door.observed_order, 2.0, 1e-9, "unequal-ratio observed order");
                near(*door.gci_fine,
                     3.0 / 412.0,
                     1e-12 * (3.0 / 412.0),
                     "unequal-ratio GCI retains analytic accuracy");
            }
        }
    }
}
void stop_verdict_uses_declared_tols() {
    for (double eta : {131.0 / 6400.0, 3.0 / 256.0}) {
        auto input = quadratic(eta);
        const auto r = report(input);
        require(!r.stop_verdict && !r.terminal_failure, "default tolerances cannot stop");
        require(r.reason == "at least one dimensionless QoI door failed", "failed door reason");
        // 15/524 exceeds 0.02; the brief's warpage-pass sentence is an arithmetic error.
        require(!r.doors[0].passed && !r.doors[1].passed && r.doors[2].passed,
                "default flags must be false,false,true");
        input.tol_rel.fill(0.05);
        const auto pass = report(input);
        require(pass.stop_verdict && !pass.terminal_failure, "0.05 permits all doors");
        require(pass.reason == "all three QoIs passed DWR rho and GCI/Stern", "success reason");
        for (const auto& door : pass.doors)
            require(door.passed, "all doors must pass");
        input.dwr_eta.fill(131.0 / 128.0); // rho=1/2: GCI alone must not pass a door.
        const auto high_eta = report(input);
        require(!high_eta.stop_verdict && !high_eta.terminal_failure, "rho gate blocks stop");
        for (const auto& door : high_eta.doors)
            require(!door.passed, "rho above tolerance blocks each door");
    }
}
void stern_oscillatory_half_range() {
    auto input = quadratic();
    const std::array values{1.0, 1.2, 1.1};
    for (std::size_t j = 0; j < kStopWindowLevels; ++j)
        input.history[j].qoi.fill(values[j]);
    for (double tolerance : {0.1, 0.05}) {
        input.tol_rel.fill(tolerance);
        const auto r = report(input);
        require(r.stop_verdict == (tolerance > 1.0 / 11.0), "Stern stop threshold");
        require(!r.terminal_failure, "Stern is a valid uncertainty branch");
        for (const auto& door : r.doors) {
            require(door.oscillatory && door.observed_order && door.gci_fine, "Stern fields");
            near(*door.observed_order, 0.0, 0.0, "Stern has order zero");
            near(*door.gci_fine, 1.0 / 11.0, 1e-14 / 11.0, "Stern half range / abs Q");
            require(door.passed == (tolerance > 1.0 / 11.0), "Stern door threshold");
        }
    }
}
void window_and_full_count_history() {
    auto input = quadratic();
    auto earlier = input.history.front();
    earlier.qoi.fill(5.0);
    earlier.counts.fill(1);
    input.history.insert(input.history.begin(), earlier);
    const auto r = report(input);
    for (const auto& door : r.doors) {
        const std::array q{11.0 / 4.0, 35.0 / 16.0, 131.0 / 64.0};
        const std::array<std::uint64_t, 3> counts{8, 64, 512};
        for (std::size_t j = 0; j < kStopWindowLevels; ++j) {
            near(door.q[j], q[j], 0.0, "only finest three Q values");
            require(door.counts[j] == counts[j], "only finest three counts");
        }
        require(door.observed_order && door.gci_fine, "window numerical fields");
        near(*door.observed_order, 2.0, 1e-9, "earlier Q does not alter window order");
        near(*door.gci_fine, 15.0 / 524.0, 1e-12 * (15.0 / 524.0), "window GCI");
    }
    for (std::size_t count : {std::size_t{8}, std::size_t{16}}) {
        input.history.front().counts[2] = count;
        closed(report(input), "non_monotonic_counts");
    }
}
void short_history() {
    for (std::size_t size = 0; size < kStopWindowLevels; ++size) {
        auto input = quadratic();
        input.history.resize(size);
        input.dwr_eta.fill(std::nullopt);
        if (size > 0) {
            input.history.front().counts.fill(0);
            input.history.front().qoi.fill(std::numeric_limits<double>::quiet_NaN());
        }
        const auto r = report(input);
        require(r.reason == "short_history" && !r.stop_verdict && !r.terminal_failure,
                "short history has priority and is nonterminal");
        for (const auto& door : r.doors)
            require(!door.passed, "short history cannot pass");
    }
}
void zero_q_fail_closed() {
    auto input = quadratic();
    input.history.back().qoi.fill(0.0);
    const auto r = report(input);
    closed(r, "zero_q_fine");
    for (const auto& door : r.doors) {
        near(door.q[2], 0.0, 0.0, "retain raw zero fine Q");
        require(!door.passed && !door.oscillatory && !door.observed_order && !door.gci_fine &&
                    !door.eta && !door.rho,
                "zero fine Q must not fabricate derived values");
    }
}
void non_monotonic_counts_fail_closed() {
    for (const auto& counts : {std::array<std::size_t, 3>{8, 8, 64},
                               std::array<std::size_t, 3>{512, 64, 8},
                               std::array<std::size_t, 3>{0, 64, 512}}) {
        for (std::size_t i = 0; i < kQoiCount; ++i) {
            auto input = quadratic();
            for (std::size_t j = 0; j < kStopWindowLevels; ++j)
                input.history[j].counts[i] = counts[j];
            const auto r = report(input);
            closed(r, "non_monotonic_counts");
            require(!r.doors[i].passed, "invalid count door cannot pass");
            for (std::size_t j = 0; j < kStopWindowLevels; ++j) {
                require(r.doors[i].counts[j] == counts[j], "retain supplied invalid counts");
                near(r.doors[i].q[j], input.history[j].qoi[i], 0.0, "retain finite raw Q");
            }
        }
    }
}
void invalid_q_eta_and_reason_priority() {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < kQoiCount; ++i) {
        for (double bad : {nan, inf, -inf}) {
            for (std::size_t j = 0; j < kStopWindowLevels; ++j) {
                auto input = quadratic();
                input.history[j].qoi[i] = bad;
                const auto r = report(input);
                closed(r, "nonfinite_q");
                require(!r.doors[i].passed, "nonfinite Q door cannot pass");
            }
        }
        for (const auto eta : {std::optional<double>{},
                               std::optional<double>{nan},
                               std::optional<double>{inf},
                               std::optional<double>{-inf},
                               std::optional<double>{-1.0}}) {
            auto input = quadratic();
            input.dwr_eta[i] = eta;
            const auto r = report(input);
            closed(r, "missing_or_invalid_eta");
            require(!r.doors[i].passed && !r.doors[i].rho,
                    "invalid eta cannot pass or produce rho");
            if (!eta || !std::isfinite(*eta))
                require(!r.doors[i].eta, "missing/nonfinite eta is null");
        }
    }
    auto input = quadratic();
    input.dwr_eta[0].reset();
    input.history.back().qoi[1] = 0.0;
    closed(report(input), "zero_q_fine");
    input.history.front().qoi[2] = nan;
    closed(report(input), "nonfinite_q");
    input.history[1].counts[2] = 8;
    closed(report(input), "non_monotonic_counts");
}
void numerical_validation() {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    for (const auto bad : {std::optional<double>{},
                           std::optional<double>{0.0},
                           std::optional<double>{-1.0},
                           std::optional<double>{nan},
                           std::optional<double>{inf}}) {
        auto input = quadratic();
        input.tol_rel[1] = bad;
        invalid_without_frozen_reason(input);
        input = quadratic();
        input.gci_policy[1].theoretical_order = bad;
        invalid_without_frozen_reason(input);
    }
    for (const auto policy : {GciPolicy{2.0, -0.1, 1e-12, 8.0},
                              GciPolicy{2.0, 0.1, 1.0, 8.0},
                              GciPolicy{2.0, 0.1, 1e-12, 1.0}}) {
        auto input = quadratic();
        input.gci_policy[1] = policy;
        invalid_without_frozen_reason(input);
    }
    auto input = quadratic();
    input.history.front().counts.fill(1);
    input.history.insert(input.history.begin(), input.history.front());
    input.history.front().counts.fill(0); // zero counts still take priority
    input.history.front().qoi.fill(nan);
    closed(report(input), "non_monotonic_counts");
    input.history.front().counts.fill(1);
    input.history[1].counts.fill(8);
    input.history[2].counts.fill(64);
    input.history[3].counts.fill(512);
    invalid_without_frozen_reason(input); // full-history gci rejects earlier nonfinite Q
    input = quadratic();
    input.history.back().qoi.fill(std::numeric_limits<double>::min());
    input.dwr_eta.fill(std::numeric_limits<double>::max());
    invalid_without_frozen_reason(input); // binary64 eta/abs(Q) overflows
}
void terminal_report_has_no_partial_success() {
    auto input = quadratic();
    input.tol_rel.fill(0.05);
    input.history.back().qoi[2] = 0.0;
    const auto r = report(input);
    closed(r, "zero_q_fine");
    for (const auto& door : r.doors)
        require(!door.passed && !door.oscillatory && !door.observed_order && !door.gci_fine &&
                    !door.eta && !door.rho,
                "terminal report must not retain partial derived results");
    near(r.doors[0].q[2], 131.0 / 64.0, 0.0, "unaffected raw Q retained");
}
} // namespace

int main() {
    int failures = 0;
    const auto run = [&](const char* name, auto test) {
        try {
            test();
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    };
    run("analytic_quadratic_order_and_richardson", analytic_quadratic_order_and_richardson);
    run("rho_is_eta_over_abs_q", rho_is_eta_over_abs_q);
    run("unequal_ratios_preserve_analytic_gci", unequal_ratios_preserve_analytic_gci);
    run("stop_verdict_uses_declared_tols", stop_verdict_uses_declared_tols);
    run("stern_oscillatory_half_range", stern_oscillatory_half_range);
    run("window_and_full_count_history", window_and_full_count_history);
    run("short_history", short_history);
    run("zero_q_fail_closed", zero_q_fail_closed);
    run("non_monotonic_counts_fail_closed", non_monotonic_counts_fail_closed);
    run("invalid_q_eta_and_reason_priority", invalid_q_eta_and_reason_priority);
    run("numerical_validation", numerical_validation);
    run("terminal_report_has_no_partial_success", terminal_report_has_no_partial_success);
    return failures == 0 ? 0 : 1;
}
