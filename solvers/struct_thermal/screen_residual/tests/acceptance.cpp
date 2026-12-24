#include "../fixtures/synthetic.hpp"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <sys/resource.h>
using namespace chipcae::struct_thermal::screen_residual;
namespace {
std::size_t assertions = 0, failures = 0;
std::ofstream evidence("screen_ls_residual-evidence.tsv");
void check(bool ok, const std::string& name) {
    ++assertions;
    failures += !ok;
    evidence << name << '\t' << (ok ? "PASS" : "FAIL") << '\n';
    if (!ok)
        std::cout << "FAIL " << name << '\n';
}
bool exact(double a, double b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}
void gates() {
    for (auto gate : {Gate::relative, Gate::cell, Gate::global, Gate::adiabatic}) {
        const double t = gate == Gate::relative ? 3e-10 : gate == Gate::cell ? 1e-8 : 1e-9;
        const std::array<double, 3> values{std::nextafter(t, 0), t, std::nextafter(t, INFINITY)};
        for (std::size_t n = 0; n < values.size(); ++n) {
            for (double sign : {-1.0, 1.0}) {
                if (gate == Gate::relative && sign < 0)
                    continue;
                const auto want =
                    n == 0 || (n == 1 && gate == Gate::relative) ? Status::pass : Status::fail;
                check(compare(gate, sign * values[n]) == want,
                      "gate/" + std::to_string(static_cast<int>(gate)) + "/" + std::to_string(n) +
                          "/" + std::to_string(sign));
            }
        }
    }
    // A zero global sum cannot hide two separately failing adiabatic sides.
    check(compare(Gate::global, 0) == Status::pass, "cancel/global");
    check(compare(Gate::adiabatic, 2e-9) == Status::fail, "cancel/side-positive");
    check(compare(Gate::adiabatic, -2e-9) == Status::fail, "cancel/side-negative");
}
void residuals() {
    auto in = fixtures::cube();
    auto r = evaluate_residual(in);
    check(r.status == Status::pass, "analytic/status");
    check(r.residual.size() == 1 && exact(r.residual[0], 0), "analytic/signed-row");
    check(r.relative && exact(*r.relative, 0), "analytic/relative");
    in.pc_residual = 1e100;
    check(evaluate_residual(in).status == Status::pass, "pc/bad-diagnostic-does-not-veto");
    in.x = {2};
    in.pc_residual = 0;
    r = evaluate_residual(in);
    check(r.status == Status::fail, "pc/good-diagnostic-does-not-approve");
    check(r.residual.size() == 1 && exact(r.residual[0], -4), "row/sign-b-minus-Ax");
    in = fixtures::cube();
    in.native_success = false;
    check(evaluate_residual(in).status == Status::fail, "native/exit-failure");
    in = fixtures::cube();
    in.iterations = 11;
    check(evaluate_residual(in).status == Status::fail, "native/iteration-limit");
    in = fixtures::cube();
    in.x = {std::nextafter(1.0, 2.0)};
    in.rtol = 1e-20;
    check(evaluate_residual(in).status == Status::fail, "native/stricter-effective-tolerance");
    in = fixtures::cube();
    in.rhs = {0};
    in.source = {0};
    in.x = {0};
    in.native_zero = true;
    r = evaluate_residual(in);
    check(r.status == Status::pass && r.zero_branch && !r.relative, "zero/no-invented-denominator");
    in.x = {1};
    check(evaluate_residual(in).status == Status::fail, "zero/nonzero-x");
    in.x = {0};
    in.native_zero = false;
    check(evaluate_residual(in).status == Status::fail, "zero/native-branch-required");
    in.rhs = {std::numeric_limits<double>::denorm_min()};
    in.source = in.rhs;
    r = evaluate_residual(in);
    check(!r.zero_branch && r.relative && exact(*r.relative, 1), "subnormal/nonzero-rhs-norm");
    in = fixtures::cube();
    in.x = {std::numeric_limits<double>::denorm_min()};
    in.rhs = {2 * std::numeric_limits<double>::denorm_min()};
    in.source = in.rhs;
    in.boundaries = {{0, 4, 0.75, 0}, {0, 5, 0.75, 0}};
    check(evaluate_residual(in).status == Status::rejected,
          "subnormal/product-error-cannot-certify");
    in = fixtures::cube();
    in.axes[0] = {0, 1, 2, 3, 4};
    const double tiny = std::numeric_limits<double>::denorm_min();
    in.rhs.assign(4, tiny * 0x1p32);
    in.source = in.rhs;
    in.x.assign(4, 1);
    for (unsigned a = 0; a < 3; ++a) {
        in.g[a].assign(4, 0);
        in.conductivity[a].assign(4, 1);
    }
    in.g[0] = {1, 1, 1, 0};
    in.boundaries.clear();
    for (std::size_t c = 0; c < 4; ++c)
        in.boundaries.push_back({c, 4, in.rhs[c] - tiny, 0});
    in.rtol = 2e-10;
    r = evaluate_residual(in);
    check(r.status == Status::fail && r.relative && *r.relative > in.rtol,
          "subnormal/scaled-relative-crosses-effective-threshold");
    // b - (2^54+1)*1: separately accumulated boundary products preserve -1.
    in = fixtures::cube();
    in.boundaries = {{0, 4, 0x1p54, 0}, {0, 5, 1, 0}};
    in.rhs = {0x1p54};
    in.source = in.rhs;
    r = evaluate_residual(in);
    check(r.residual.size() == 1 && exact(r.residual[0], -1),
          "compensation/cancellation-lost-by-ordinary-sum");
    in = fixtures::cube();
    in.axes[0] = {0, 1, 2};
    in.x.assign(2, 1 + 0x1p-52);
    in.rhs = in.source = {1, 1};
    in.boundaries.clear();
    for (unsigned a = 0; a < 3; ++a) {
        in.g[a] = {a == 0 ? 0x1p160 + 0x1p108 : 0, 0};
        in.conductivity[a] = {1, 1};
    }
    r = evaluate_residual(in);
    check(r.status == Status::fail && r.relative && exact(*r.relative, 1) &&
              r.residual.size() == 2 && exact(r.residual[0], 1) && exact(r.residual[1], 1),
          "compensation/opposite-product-errors-preserve-unit-rhs");
    in = fixtures::cube();
    in.rhs = {0x1p1020};
    in.source = in.rhs;
    in.x = {0x1p1018};
    r = evaluate_residual(in);
    check(r.status == Status::pass && r.relative && exact(*r.relative, 0),
          "norm/no-square-overflow");
}
void rejection() {
    for (double bad : {NAN, INFINITY, -INFINITY}) {
        for (int field = 0; field < 5; ++field) {
            auto in = fixtures::cube();
            if (field == 0)
                in.axes[0][1] = bad;
            if (field == 1)
                in.g[0][0] = bad;
            if (field == 2)
                in.boundaries[0].conductance = bad;
            if (field == 3)
                in.rhs[0] = bad;
            if (field == 4)
                in.x[0] = bad;
            check(evaluate_residual(in).status == Status::rejected,
                  "nonfinite/" + std::to_string(field) + "/" + std::to_string(bad));
        }
    }
    for (int fault = 0; fault < 8; ++fault) {
        auto in = fixtures::cube();
        if (fault == 0)
            in.axes[0] = {0, 0};
        if (fault == 1)
            in.axes[0] = {1, 0};
        if (fault == 2)
            in.g[0][0] = 1;
        if (fault == 3)
            in.rhs.clear();
        if (fault == 4)
            in.boundaries.push_back(in.boundaries[0]);
        if (fault == 5)
            in.boundaries[0].cell = 1;
        if (fault == 6)
            in.x[0] = std::numeric_limits<double>::max();
        if (fault == 7)
            in.boundaries[0].conductance = -1;
        check(evaluate_residual(in).status == Status::rejected, "invalid/" + std::to_string(fault));
    }
}
void balance() {
    const auto r = evaluate_balance(fixtures::cube());
    check(r.status == Status::pass, "balance/analytic-status");
    check(r.cell_balance.size() == 1 && exact(r.cell_balance[0], 0), "balance/cell-zero");
    check(exact(r.side_power[4], 2) && exact(r.side_power[5], 2), "balance/bottom-top-independent");
    check(exact(r.global_balance, 0), "balance/global");
    for (std::size_t side = 0; side < 4; ++side)
        check(exact(r.side_power[side], 0), "balance/adiabatic-" + std::to_string(side));
    auto in = fixtures::cube();
    in.conductivity[2][0] = 0x1p53;
    in.bottom_temperature = 1;
    in.ambient_temperature = 0;
    in.top_film_resistance = 1;
    in.source = {0};
    const auto film = evaluate_balance(in);
    check(film.status == Status::fail && film.face_outward.size() == 6 &&
              std::abs(film.face_outward[5] - 1) < 1e-15,
          "balance/film-high-contrast-flux");
    in = fixtures::cube();
    in.conductivity[2][0] = 0x1p53;
    in.bottom_temperature = 2;
    in.ambient_temperature = 0x1p-54;
    in.top_film_resistance = 0;
    in.source = {0};
    const auto cancellation = evaluate_balance(in);
    check(cancellation.status == Status::fail && cancellation.cell_balance.size() == 1 &&
              exact(cancellation.cell_balance[0], -1) && exact(cancellation.global_balance, -1),
          "balance/temperature-subtraction-retains-unit-power");
    in = fixtures::cube();
    in.conductivity[2][0] = 1e-310;
    in.x = {1e308};
    in.bottom_temperature = 1e308;
    in.ambient_temperature = 0;
    in.top_film_resistance = 0;
    in.source = {0};
    const auto tiny_flux = evaluate_balance(in);
    check(tiny_flux.status == Status::fail && tiny_flux.face_outward.size() == 6 &&
              std::abs(tiny_flux.face_outward[5] - 0.02) < 1e-12,
          "balance/subnormal-conductivity-nonzero-top-flux");
    in = fixtures::cube();
    in.axes[0] = {0, 1, 2};
    in.x = {1, 0};
    in.rhs = in.source = {0, 0};
    for (unsigned a = 0; a < 3; ++a) {
        in.g[a] = {a == 0 ? 1.0 : 0.0, 0};
        in.conductivity[a] = {1, 1};
    }
    in.conductivity[0] = {0x1p53, 0.5};
    in.boundaries.clear();
    const auto pair = evaluate_balance(in);
    check(pair.status == Status::fail && pair.face_outward.size() == 12 &&
              std::abs(pair.face_outward[1] - 1) < 1e-15 &&
              std::abs(pair.face_outward[6] + 1) < 1e-15,
          "balance/internal-high-contrast-both-outward");
    in = fixtures::cube();
    in.g[0][0] = 8;
    check(evaluate_balance(in).status == Status::rejected, "balance/no-production-G-self-proof");
    in = fixtures::cube();
    in.source = {5};
    const auto mismatch = evaluate_balance(in);
    check(mismatch.status == Status::fail && mismatch.cell_balance.size() == 1 &&
              exact(mismatch.cell_balance[0], -1),
          "balance/source-mismatch-signed");
}
void bindings() {
    BindingV1 plan;
    auto r = validate_binding(plan, plan);
    check(r.status == Status::rejected && !r.eligible && !r.reason.empty(),
          "lock/missing-refuses-dispatch");
    plan.lock_present = true;
    plan.double_signed = true;
    plan.independent = true;
    check(validate_binding(plan, plan).status == Status::pass, "binding/matching-synthetic");
    for (auto field : {&BindingV1::threads,
                       &BindingV1::axes,
                       &BindingV1::transfer,
                       &BindingV1::pc,
                       &BindingV1::tolerance,
                       &BindingV1::g,
                       &BindingV1::order,
                       &BindingV1::mg,
                       &BindingV1::source,
                       &BindingV1::rhs,
                       &BindingV1::solution,
                       &BindingV1::method}) {
        auto actual = plan;
        actual.*field += "-changed";
        check(validate_binding(plan, actual).status == Status::rejected,
              "binding/changed-" + (plan.*field));
    }
    for (int fault = 0; fault < 6; ++fault) {
        auto actual = plan;
        if (fault == 0)
            actual.double_signed = false;
        if (fault == 1)
            actual.independent = false;
        if (fault == 2)
            actual.duplicate = true;
        if (fault == 3)
            actual.missing = true;
        if (fault == 4)
            actual.conflict = true;
        if (fault == 5)
            actual.capability = "other";
        r = validate_binding(plan, actual);
        check((r.status == Status::rejected || r.status == Status::unverified) && !r.eligible &&
                  !r.reason.empty(),
              "lock/incomplete-" + std::to_string(fault));
    }
}
} // namespace
int main() {
    const auto start = std::chrono::steady_clock::now();
    gates();
    residuals();
    rejection();
    balance();
    bindings();
    std::size_t n = 0;
    for (std::size_t i = 0; i < 2; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t k = 0; k < 4; ++k) {
                check(cell_id(i, j, k, 2, 4) == fixtures::ids[n], "index/" + std::to_string(n));
                ++n;
            }
    // Includes both review cancellation regressions.
    check(assertions == 123, "driver/nonempty-coverage");
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    evidence << "engineering\tUNVERIFIED\tchecker-lock sections 2,5: independent double-sign "
                "evidence absent; eligible=false\n";
    evidence << "cells\t24\nexchange_bytes\t0\npeak_rss_kib\t" << usage.ru_maxrss
             << "\nwall_seconds\t"
             << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
             << '\n';
    std::cout << "assertions=" << assertions << " failures=" << failures << " skips=0\n";
    return failures || !evidence ? 1 : 0;
}
