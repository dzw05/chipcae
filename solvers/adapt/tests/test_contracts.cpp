#include "common.hpp"

#include <array>

using namespace chipcae::adapt;
using namespace test;

void marking_and_reconstruction() {
    const std::array<double, 3> indicators{4.0, 9.0, 0.0};
    const auto marked = doerfler(indicators, kDoerflerTheta);
    require(marked && *marked.value == std::vector<std::size_t>{1, 0}, "Dorfler bulk coverage");
    require(!doerfler(indicators, 0.0), "zero theta must fail");
    // A fixed algorithm-contract probe, not a per-MMS marking adjustment.
    constexpr double kSelectiveTheta = 0.5;
    const auto selective = doerfler(indicators, kSelectiveTheta);
    require(selective && *selective.value == std::vector<std::size_t>{1},
            "Dorfler returns the minimal sorted bulk, not all positive cells");
    const std::array<double, 2> negative{1.0, -1.0};
    require(!doerfler(negative, kDoerflerTheta), "negative indicator must fail");
    const std::array<double, 1> nan{std::numeric_limits<double>::quiet_NaN()};
    require(!doerfler(nan, kDoerflerTheta), "NaN must fail");
    const std::array<double, 2> zeros{};
    require(doerfler(zeros, kDoerflerTheta).value->empty(), "zero error needs no refinement");

    // Independent constrained quadratic: min 2*x*x+y*y with x+y=3 gives (1,2).
    EquilibrationSystem system{
        Matrix(2, 2), Matrix(1, 2), {0.0, 0.0}, {3.0}, kEquilibriumTolerance, 0.0};
    system.metric(0, 0) = 2.0;
    system.metric(1, 1) = 1.0;
    system.constraints(0, 0) = 1.0;
    system.constraints(0, 1) = 1.0;
    const auto heat = equilibrated_heat(system), stress = equilibrated_stress(system);
    require(heat && stress, "both reconstructions must solve admissibility constraints");
    close(heat.value->coefficients[0], 1.0, "minimum complementary energy x");
    close(heat.value->coefficients[1], 2.0, "minimum complementary energy y");
    close(heat.value->energy_bound, std::sqrt(6.0), "Prager Synge energy norm");
    close(stress.value->energy_bound, std::sqrt(6.0), "stress compliance energy norm");
    const std::array<double, 2> dual{2.0, 1.0};
    auto eq = equilibrated_goal(system, *heat.value, dual, 0.0, 0.0, 0.0);
    require(static_cast<bool>(eq), "goal conversion");
    close(eq.value->eta, 4.0, "paired goal units");
    require(!equilibrated_goal(system, *heat.value, dual, std::nullopt, 0.0, 0.0),
            "missing dual bound");
    auto oscillation_system = system;
    oscillation_system.data_oscillation_bound = 1.0;
    auto with_osc = equilibrated_heat(oscillation_system);
    eq = equilibrated_goal(oscillation_system, *with_osc.value, dual, 0.0, 0.0, 0.0);
    close(eq.value->eta, 4.0 + std::sqrt(3.0), "data oscillation separate goal contribution");
    const std::array<double, 1> residual{3.0}, adjoint{4.0 / 3.0};
    close(dwr(residual, adjoint, 0.0, 0.0).value->eta, 4.0, "DWR residual adjoint pairing");
    require(!dwr(residual, adjoint, 0.0, std::nullopt), "missing nonlinear remainder fails");
    system.relative_equilibrium_tolerance.reset();
    require(!equilibrated_heat(system), "missing equilibrium tolerance fails");
    system.relative_equilibrium_tolerance = kEquilibriumTolerance;
    system.metric(0, 0) = -2.0;
    require(!equilibrated_stress(system), "indefinite compliance fails");
    system.metric(0, 0) = 2.0;
    system.constraints = Matrix(2, 2);
    system.loads = {1.0, 2.0};
    system.constraints(0, 0) = 1.0;
    system.constraints(1, 0) = 1.0;
    require(!equilibrated_heat(system), "dependent constraints fail");
    system.loads = {1.0, 1.0};
    require(!equilibrated_heat(system), "consistent redundant constraints also fail");
}

StopInput passing_input() {
    StopInput input;
    input.characteristic = characteristic();
    input.tol_rel = {kHeatTolerance, kWarpageTolerance, kTractionTolerance};
    input.equilibrated_eta = {0.001, 0.001, 0.001};
    input.dwr_eta = input.equilibrated_eta;
    input.gci_policy.fill(gci_policy());
    input.effectivity_policy = effectivity_policy();
    for (std::size_t level = 0; level < 3; ++level) {
        const double h = std::ldexp(1.0, -static_cast<int>(level + 1));
        LevelRecord record;
        record.qoi.fill(1.0 + h * h / 8.0);
        record.counts.fill(std::size_t{8} << (3 * level));
        record.peak_rss_mib = 1;
        input.history.push_back(record);
    }
    for (auto& evidence : input.effectivity) {
        // Independent formal sequence Q(h)=1+h^2 at h=0.2 and h=0.1;
        // prescribed estimator ratios 1 / (1.5 then 1.2) exercise the doors;
        // energy-norm effectivity 1.5 then 1.25 is the [1,3]-gated evidence.
        evidence.origin = ReferenceOrigin::Analytic;
        evidence.levels = {{0.04, 0.04, 0.06, 0.2, 0.3}, {0.01, 0.01, 0.012, 0.1, 0.125}};
    }
    return input;
}
void stern_branch_contracts() {
    const std::array<std::size_t, 3> n{8, 64, 512};
    struct Case {
        std::array<double, 3> q;
        bool valid, oscillatory, stop;
        double value;
    };
    const std::array<Case, 10> cases{{
        {{{1.000, 1.010, 1.030}}, false, false, false, 0}, // R=2
        {{{1.000, 1.001, 1.002}}, false, false, false, 0}, // R=1
        {{{1.030, 1.020, 1.000}}, false, false, false, 0}, // descending R=2
        {{{1.000, 1.004, 1.001}}, true, true, true, .002 / 1.001},
        {{{1.0, 1.0, 1.0}}, true, true, true, 0},
        {{{1.0, 1.004, 1.004}}, true, true, true, .002 / 1.004},
        {{{1.0, 1.0, 1.001}}, false, false, false, 0},
        {{{1.0, 1.0 + 2e-15, 1.0 + 4e-15}}, true, true, true, 0},
        {{{1.0, 1.004, 1.004 + 2e-15}}, true, true, true, .002 / 1.004},
        {{{1.0, 1.0 + 2e-15, 1.001}}, false, false, false, 0},
    }};
    for (const auto& c : cases) {
        const auto cross = gci(c.q, n, 1, gci_policy());
        require(bool(cross) == c.valid, "§8.6 window classification");
        if (cross) {
            require(cross.value->oscillatory == c.oscillatory, "Stern branch flag");
            close(cross.value->value, c.value, "independent half-range or plateau uncertainty");
        } else {
            require(cross.error == "divergent window (R>=1)", "divergence reason");
        }
        auto input = passing_input();
        input.dwr_eta.fill(1e-20); // tiny rho must never hide divergence
        for (std::size_t i = 0; i < 3; ++i)
            input.history[i].qoi[0] = c.q[i];
        // Zhiwei 2026-12-02 18:53: a window whose max|eps|/|Q_fine| is below
        // tol/10 (heat tol 0.01 -> 1e-3) stops regardless of R. Expectation is
        // computed independently from the window values.
        const double max_change =
            std::max(std::abs(c.q[1] - c.q[0]), std::abs(c.q[2] - c.q[1])) / std::abs(c.q[2]);
        const bool under_floor = max_change < kHeatTolerance / 10.0;
        require(check_stop(input).converged == (c.stop || under_floor), "§8.6 production stop");
    }
    const std::array<double, 3> converging{1.004, 1.001, 1.00025};
    const auto richardson = gci(converging, n, 1, gci_policy());
    require(bool(richardson) && !richardson.value->oscillatory && richardson.value->order_observed,
            "monotone convergence must retain Richardson GCI");
    close(richardson.value->observed_order, 2., "monotone second order");
    close(richardson.value->value, 1.25 * .00025 / 1.00025, "monotone fine GCI");
    const std::array<double, 3> excessive_order{1.004, 1.001, 1.000999999};
    require(!gci(excessive_order, n, 1, gci_policy()),
            "monotone root above declared maximum must fail rather than use Stern");
    auto input = passing_input();
    input.dwr_eta.fill(1e-20);
    for (std::size_t i = 0; i < 3; ++i)
        input.history[i].qoi[0] = excessive_order[i];
    require(!check_stop(input).converged, "out-of-range root must not stop");
    const std::array<std::size_t, 3> unequal_n{8, 512, 4096};
    const std::array<double, 3> no_positive_root{1.0, 1.003, 1.005};
    require(!gci(no_positive_root, unequal_n, 1, gci_policy()),
            "unequal-ratio monotone window without positive root must fail");
}
void noise_floor_contracts() {
    // Zhiwei 2026-12-02 18:53 (owner gate ruling): over the finest three
    // levels, max|eps|/|Q_fine| < tol/10 converges regardless of R; |Q|=0
    // stays fail-closed; rho = eta/|Q| <= tol is still required.
    // Plateau wobble with R > 1 below the heat floor (1e-3): values mirror
    // the measured L17-L19 temperature window shape (eps 6.7e-4, 9.1e-4).
    {
        auto wobble = passing_input();
        wobble.dwr_eta.fill(1e-20);
        wobble.history[0].qoi[0] = 4.14419066;
        wobble.history[1].qoi[0] = 4.14486449;
        wobble.history[2].qoi[0] = 4.14577113;
        const std::array<double, 3> q{4.14419066, 4.14486449, 4.14577113};
        require(!gci(q, std::array<std::size_t, 3>{8, 64, 512}, 1, gci_policy()),
                "R>1 wobble is still classified divergent by gci()");
        const auto report = check_stop(wobble);
        require(report.converged, "plateau wobble with R>1 under the noise floor stops");
        require(report.doors[0].noise_floor, "door decided by the noise floor");
        close(report.doors[0].gci_value, (4.14577113 - 4.14486449) / 4.14577113,
              "floor value = max|eps|/|Q_fine|");
    }
    // Divergent window above the floor still fails: eps 2e-3, 4e-3 on Q~1.
    {
        auto divergent = passing_input();
        divergent.dwr_eta.fill(1e-20);
        divergent.history[0].qoi[0] = 1.000;
        divergent.history[1].qoi[0] = 1.002;
        divergent.history[2].qoi[0] = 1.006;
        const auto report = check_stop(divergent);
        require(!report.converged, "divergent window above the noise floor fails");
        require(report.reason == "divergent window (R>=1)", "divergence reason above floor");
    }
    // Just above the floor (max change 1.0001e-3 > 1e-3, R<1 but no root in
    // range for this near-R=1 window) fails.
    {
        auto edge = passing_input();
        edge.dwr_eta.fill(1e-20);
        edge.history[0].qoi[0] = 0.9979999;
        edge.history[1].qoi[0] = 0.999;
        edge.history[2].qoi[0] = 1.0;
        require(!check_stop(edge).converged, "window just above tol/10 is not below the floor");
    }
    // Per-QoI tolerance: warpage tol 0.02 -> floor 2e-3. A divergent warpage
    // window with max change 1.5e-3 stops; the same window on heat fails.
    {
        auto warp = passing_input();
        warp.dwr_eta.fill(1e-20);
        warp.history[0].qoi[1] = 1.0000;
        warp.history[1].qoi[1] = 1.0005;
        warp.history[2].qoi[1] = 1.0020;
        auto report = check_stop(warp);
        require(report.converged && report.doors[1].noise_floor,
                "warpage floor uses its own tol 0.02");
        auto heat = passing_input();
        heat.dwr_eta.fill(1e-20);
        heat.history[0].qoi[0] = 1.0000;
        heat.history[1].qoi[0] = 1.0005;
        heat.history[2].qoi[0] = 1.0020;
        require(!check_stop(heat).converged, "same window above the heat floor fails");
    }
    // rho is still required under the floor.
    {
        auto rho = passing_input();
        for (auto& level : rho.history)
            level.qoi[0] = 2.0;
        rho.history[2].qoi[0] = 2.0 + 1e-6;
        rho.dwr_eta[0] = 0.03; // rho = 0.015 > 0.01
        require(!check_stop(rho).converged, "noise floor never bypasses rho <= tol");
    }
    // |Q_fine| = 0 stays fail-closed even with zero changes.
    {
        auto zero = passing_input();
        for (auto& level : zero.history)
            level.qoi[2] = 0.0;
        require(!check_stop(zero).converged, "|Q|=0 fails closed under the noise floor");
    }
    // Two levels never meet the floor (window needs three).
    {
        auto two = passing_input();
        two.history.pop_back();
        for (auto& level : two.history)
            level.qoi.fill(1.0);
        const auto report = check_stop(two);
        require(!report.doors[0].noise_floor, "fewer than three levels never use the floor");
    }
    // Grid counts must still strictly increase under the floor.
    {
        auto counts = passing_input();
        for (auto& level : counts.history)
            level.qoi.fill(1.0);
        counts.history[2].counts[0] = counts.history[1].counts[0];
        require(!check_stop(counts).converged, "noise floor keeps grid-count monotonicity");
    }
}
void stop_contracts() {
    auto input = passing_input();
    auto report = check_stop(input);
    require(report.converged, "all three dimensionless doors must pass analytic h^2 sequence");
    close(report.doors[0].observed_order, kTheoreticalOrder, "equal ratio observed order");
    close(report.doors[0].safety_factor, 1.25, "three level safety factor");
    input.tol_rel[1].reset();
    require(!check_stop(input).converged, "omitted warpage tol_rel must FAIL CLOSED");
    input = passing_input();
    input.dwr_eta[2].reset();
    require(!check_stop(input).converged, "missing estimator fails");
    input = passing_input();
    input.dwr_eta[1] = 1.0;
    require(!check_stop(input).converged, "warpage cannot be manually stopped");
    input = passing_input();
    input.equilibrated_eta[1] = 1.0;
    require(check_stop(input).converged, "goal product bound is report-only");
    input = passing_input();
    input.effectivity[0].levels = {{0.04, 0.4, 0.06, 0.2, 0.3}, {0.01, 0.5, 0.012, 0.1, 0.125}};
    require(check_stop(input).converged, "product effectivity outside [1,3] is report-only");
    input = passing_input();
    input.effectivity[0].levels = {{0.04, 0.04, 0.06}, {0.01, 0.01, 0.012}};
    require(check_stop(input).converged, "missing energy-norm evidence is diagnostic only");
    input = passing_input();
    input.effectivity[0].levels = {{0.04, 0.04, 0.06, 0.2, 0.7}, {0.01, 0.01, 0.012, 0.1, 0.125}};
    require(check_stop(input).converged, "energy effectivity above 3 is diagnostic only");
    input = passing_input();
    input.effectivity[0].levels = {{0.04, 0.04, 0.06, 0.2, 0.1}, {0.01, 0.01, 0.012, 0.1, 0.125}};
    require(check_stop(input).converged, "energy effectivity below 1 is diagnostic only");
    input = passing_input();
    input.history[1].peak_rss_mib = kRssLimitMiB + 1;
    report = check_stop(input);
    require(!report.converged && report.terminal_failure, "any level excessive RSS terminates");
    input = passing_input();
    input.history[0].peak_rss_mib.reset();
    require(!check_stop(input).converged, "unknown RSS fails");
    input = passing_input();
    input.history[0].qoi[0] = 1.0;
    input.history[1].qoi[0] = 2.0;
    input.history[2].qoi[0] = 4.0;
    require(!check_stop(input).converged, "forced non-positive p_obs cannot converge");
    input = passing_input();
    input.history[1].qoi[0] = 0.0;
    require(!check_stop(input).converged, "oscillating Q cannot converge");
    {
        // Finest-three window (Zhiwei 2026-12-02 11:10 / 11:38): an oscillation
        // before the window is ignored; one inside it is judged by Stern
        // U/|Q|. Grid-count strict monotonicity stays on the full history.
        auto early = passing_input();
        LevelRecord coarse = early.history.front();
        coarse.qoi.fill(0.5);
        coarse.counts.fill(1);
        early.history.insert(early.history.begin(), coarse);
        require(check_stop(early).converged, "oscillation before the finest three is ignored");
        early.history[2].qoi[0] = 0.0;
        require(!check_stop(early).converged, "oscillation inside the finest three fails");
    }
    {
        // Zhiwei 2026-12-02 11:38 (Stern et al. 2001): an oscillating window
        // stops only when U/|Q| = (max-min)/(2|Q_fine|) is below tol.
        auto small = passing_input();
        small.history[0].qoi[0] = 1.0020;
        small.history[1].qoi[0] = 1.0010;
        small.history[2].qoi[0] = 1.0015;
        report = check_stop(small);
        require(report.converged, "oscillatory U/|Q| below tol passes");
        close(report.doors[0].gci_value, 0.0005 / 1.0015, "Stern U/|Q| value");
        auto large = passing_input();
        large.history[0].qoi[0] = 1.10;
        large.history[1].qoi[0] = 1.00;
        large.history[2].qoi[0] = 1.05;
        require(!check_stop(large).converged, "oscillatory U/|Q| above tol fails");
    }
    {
        // solver-architect ruling §8.6 2026-12-02 17:58 (Stern et al. 2001).
        // A zero coarse change followed by a nonzero change is divergent.
        auto plateau = passing_input();
        plateau.history[0].qoi[0] = 1.0000;
        plateau.history[1].qoi[0] = 1.0000;
        plateau.history[2].qoi[0] = 1.0010;
        report = check_stop(plateau);
        // Zhiwei 2026-12-02 18:53: max|eps|/|Q| = 0.001/1.001 < 0.01/10, so
        // the noise floor now stops this window although gci() calls it R>=1.
        require(!gci(std::array<double, 3>{1.0, 1.0, 1.001},
                     std::array<std::size_t, 3>{8, 64, 512}, 1, gci_policy()),
                "zero coarse and nonzero fine change stays divergent in gci()");
        require(report.converged && report.doors[0].noise_floor,
                "zero coarse change under the noise floor stops (18:53)");
        plateau.history[2].qoi[0] = 1.0011; // 0.0011/1.0011 > 1e-3: above floor
        require(!check_stop(plateau).converged, "zero coarse change above the floor must fail");
        auto growing = passing_input();
        growing.history[0].qoi[0] = 1.0000;
        growing.history[1].qoi[0] = 1.0001;
        growing.history[2].qoi[0] = 1.0020;
        report = check_stop(growing);
        require(!report.converged, "growing changes cannot use Stern even with small range");
        auto wide = passing_input();
        wide.history[0].qoi[0] = 1.00;
        wide.history[1].qoi[0] = 1.00;
        wide.history[2].qoi[0] = 1.05;
        require(!check_stop(wide).converged, "zero coarse change followed by wide change fails");
        auto zero = passing_input();
        zero.history[0].qoi[0] = 0.02;
        zero.history[1].qoi[0] = 0.01;
        zero.history[2].qoi[0] = 0.0;
        require(!check_stop(zero).converged, "Stern with |Q_fine|=0 fails closed");
    }
    {
        // Band checks use the finest three evidence levels (Zhiwei 11:38):
        // an out-of-band coarse level before the window is ignored.
        auto banded = passing_input();
        for (auto& e : banded.effectivity) {
            e.levels.insert(e.levels.begin(), {0.08, 0.08, 0.12, 0.2, 0.3});
            e.levels.insert(e.levels.begin(), {0.2, 0.2, 0.9, 1.0, 9.0});
        }
        require(check_stop(banded).converged, "out-of-band levels before the window ignored");
        banded.effectivity[0].levels.back().energy_eta = 0.5;
        require(check_stop(banded).converged,
                "out-of-band I_E inside the window is diagnostic only");
        auto no_product = passing_input();
        no_product.equilibrated_eta.fill(std::nullopt);
        require(check_stop(no_product).converged, "report-only product bound may be absent");
    }
    input = passing_input();
    input.effectivity[1].origin = ReferenceOrigin::Unspecified;
    require(check_stop(input).converged,
            "unspecified effectivity origin is allowed for production");
    {
        // Zhiwei 2026-12-02 13:45: I_dwr bands are diagnostic only; leaving
        // the historical [0.5,2] band does not fail the production door.
        auto osc = passing_input();
        osc.effectivity[0].levels = {{0.04, 0.04, 0.03868, 0.2, 0.3},
                                     {0.01, 0.01, 0.009978, 0.1, 0.125},
                                     {0.008, 0.008, 0.008096, 0.05, 0.064}};
        require(check_stop(osc).converged, "in-band I_dwr oscillation around 1 passes");
        osc.effectivity[0].levels.back().dwr_eta = 0.0168; // I_dwr = 2.1
        require(check_stop(osc).converged, "I_dwr leaving the declared band is diagnostic only");
    }
    input = passing_input();
    input.effectivity_policy.dwr_upper.reset();
    require(check_stop(input).converged, "missing effectivity band does not fail the door");
    input = passing_input();
    input.history[0].peak_rss_mib = kRssLimitMiB;
    require(check_stop(input).converged, "RSS boundary is inclusive");

    // Zhiwei 2026-12-02 15:26: characteristics never floor |Q|.
    const CharacteristicInput phys{2.0, 1.0, 1.0, 0.0, 0.1, 3.0, 4.0};
    const std::array<double, 3> tiny{1e-12, 2e-12, 3e-12};
    const auto scales = qoi_scales(tiny, phys);
    require(bool(scales), "nonzero tiny QoIs have valid denominators");
    for (std::size_t i = 0; i < 3; ++i)
        require(std::abs((*scales.value)[i] / tiny[i] - 1) < 1e-12,
                "denominator is exactly |Q| even with large characteristics");
    auto small = passing_input();
    for (auto& level : small.history)
        level.qoi[0] *= 1e-12;
    small.dwr_eta[0] = 1e-15;
    report = check_stop(small);
    require(report.converged, "relative tiny-Q sequence converges");
    close(report.doors[0].dwr_rho, 0.001 / (1 + 1.0 / 512), "rho uses eta/|Q|");
    small.history.back().qoi[0] = 0;
    require(!check_stop(small).converged, "zero fine QoI fails closed");
    require(!qoi_scales({0, 1, 1}, phys), "zero |Q| denominator fails closed");
    require(!qoi_scales({1, std::numeric_limits<double>::infinity(), 1}, phys),
            "nonfinite |Q| denominator fails closed");
    require(bool(qoi_scales(tiny, {})), "legacy characteristics are unnecessary");
    require(!qoi_scales({1, -1, 1}, phys), "negative warpage remains nonphysical");
    require(!qoi_scales({1, 1, -1}, phys), "negative traction norm remains nonphysical");

    // Unequal effective ratios: h={1/2,1/3,1/5}, Q=1+h^2/8.
    const std::array<std::size_t, 3> n{8, 27, 125};
    const std::array<double, 3> q{1.0 + 1.0 / 32.0, 1.0 + 1.0 / 72.0, 1.0 + 1.0 / 200.0};
    const auto unequal = gci(q, n, 1.0, gci_policy());
    require(static_cast<bool>(unequal), "unequal-ratio generalized Richardson root");
    close(unequal.value->observed_order, 2.0, "unequal-ratio observed order");
    close(
        unequal.value->value, 1.25 / 201.0, "analytic fine GCI uses |Q_fine| despite legacy scale");
    const std::array<double, 3> first_order{1.0 + 0.5 / 8.0, 1.0 + 0.25 / 8.0, 1.0 + 0.125 / 8.0};
    const std::array<std::size_t, 3> equal_n{8, 64, 512};
    close(gci(first_order, equal_n, 1.0, gci_policy()).value->safety_factor,
          3.0,
          "outside order neighborhood");
    close(gci(std::span(q).first(2), std::span(n).first(2), 1.0, gci_policy()).value->safety_factor,
          3.0,
          "two level safety factor");
}
int main() {
    try {
        marking_and_reconstruction();
        stern_branch_contracts();
        stop_contracts();
        noise_floor_contracts();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
