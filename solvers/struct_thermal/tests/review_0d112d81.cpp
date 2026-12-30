// Regressions for review of 0d112d81 (MUST 3, 4, 5, 7). See tests/REVIEW-0d112d81.md.
#include "../src/limits.hpp"
#include "../src/timing.hpp"
#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>

using namespace chipcae::solvers::struct_thermal;
namespace {
int failures = 0;
void expect(bool ok, const std::string& name) {
    std::cout << "REVIEW-0d112d81 " << name << (ok ? " PASS" : " FAIL") << std::endl;
    failures += !ok;
}
Problem slab() {
    Problem p;
    p.x = {0, .01};
    p.y = {0, .01};
    p.z = {0, .001, .002, .003};
    p.materials = {{Tensor::scalar, {10, 0, 0}}};
    p.material = {0, 0, 0};
    p.boundaries.resize(6, {BoundaryKind::adiabatic, 0, 0});
    p.boundaries[5] = {BoundaryKind::convective, 298.15, 1000};
    return p;
}
// Graded axes, six different boundary declarations and two material contrasts.
Problem nonuniform() {
    Problem p;
    p.x = {0, .0005, .0015, .003, .005, .0075, .0105, .014};
    p.y = {0, .002, .0025, .0045, .0075, .0115};
    p.z = {0, .0001, .0003, .0007, .0015, .0031, .0063};
    p.materials = {{Tensor::scalar, {150, 150, 150}}, {Tensor::diag3, {400, 400, 2}}};
    const std::size_t nx = 7, ny = 5, nz = 6;
    p.material.resize(nx * ny * nz);
    for (std::size_t c = 0; c < p.material.size(); ++c)
        p.material[c] = (c / nz + c % nz) % 3 == 0;
    p.boundaries = {{BoundaryKind::convective, 300, 5},
                    {BoundaryKind::convective, 310, 5000},
                    {BoundaryKind::fixed, 295, 0},
                    {BoundaryKind::adiabatic, 0, 0},
                    {BoundaryKind::fixed, 300, 0},
                    {BoundaryKind::convective, 298.15, 80}};
    p.sources.push_back({{.001, .001, .0002}, {.006, .004, .002}, 3});
    p.surface_sources.push_back({{.004, .003, .0031}, {.012, .009, .0031}, 2});
    return p;
}
double total(const Result& r) {
    double w = 0;
    for (const auto& l : r.loads)
        w += l.watts;
    return w;
}
} // namespace

int main(int argc, char** argv) {
    Kokkos::ScopeGuard guard(argc, argv);
    { // MUST 3: the assembly JSON array is bounded by the existing source-count limit.
        auto p = slab();
        std::string text = "[";
        for (std::size_t n = 0; n <= detail::max_sources; ++n)
            text += (n ? "," : "") + std::string(R"({"name":"b)") + std::to_string(n) +
                    R"(","lo":[0,0,0],"hi":[0.01,0.01,0.001],"material_id":0})";
        text += "]";
        auto a = assembly_problem(p, text);
        expect(!a && a.error().path == "assembly" && a.error().reason == "too many boxes",
               "must3_box_count_bounded");
        auto ok = assembly_problem(
            p, R"([{"name":"chip","lo":[0,0,0],"hi":[0.01,0.01,0.001],"material_id":0}])");
        expect(bool(ok), "must3_small_assembly_still_accepted");
    }
    { // MUST 4: coarse boundary conductance only affects the preconditioner. With graded
        // axes and non-uniform boundary data every operator must still meet the unchanged
        // fine-grid gates (true residual 1e-12, cell balance and global balance).
        auto p = nonuniform();
        Result first;
        bool have = false, agree = true;
        for (auto op : {Operator::stencil, Operator::sparse, Operator::matrix_free}) {
            Options o;
            o.op = op;
            auto r = solve(p, o);
            if (!r) {
                std::cerr << r.error().path << ": " << r.error().reason << "\n";
                expect(false, "must4_nonuniform_solve");
                continue;
            }
            const auto& b = r.value().balance;
            expect(r.value().levels > 1, "must4_multigrid_hierarchy_used");
            expect(r.value().true_relative_residual <= 1e-12, "must4_true_residual_gate");
            expect(b.max_cell_W < 1e-8 && std::abs(b.global_W) < 1e-9, "must4_balance");
            expect(b.max_jump_W < 1e-8 && b.max_robin_error_W < 1e-9, "must4_face_closure");
            if (!have) {
                first = r.value();
                have = true;
            } else
                for (std::size_t c = 0; c < first.rise.size(); ++c)
                    agree = agree && std::abs(first.rise[c] - r.value().rise[c]) <=
                                         1e-9 * std::max(1.0, std::abs(first.rise[c]));
        }
        expect(have && agree, "must4_operators_agree");
    }
    { // MUST 5: loads are user sources first, then one per surface source; overlapping
        // non-identical surface rectangles add, exactly like overlapping volume sources.
        auto p = slab();
        p.sources.push_back({{0, 0, .001}, {.01, .01, .002}, 4});
        p.surface_sources.push_back({{0, 0, 0}, {.01, .01, 0}, 30});
        p.surface_sources.push_back({{0, 0, 0}, {.005, .01, 0}, 6});
        auto r = solve(p);
        expect(bool(r), "must5_overlap_solve");
        if (r) {
            const auto& v = r.value();
            expect(v.loads.size() == 3, "must5_one_load_per_source");
            expect(std::abs(v.loads[0].watts - 4) < 1e-12 &&
                       std::abs(v.loads[1].watts - 30) < 1e-12 &&
                       std::abs(v.loads[2].watts - 6) < 1e-12,
                   "must5_surface_loads_follow_user_sources");
            expect(std::abs(total(v) - 40) < 1e-12 && std::abs(v.balance.input_W - 40) < 1e-9,
                   "must5_overlap_adds");
        }
        auto twice = p;
        twice.surface_sources.push_back(p.surface_sources[0]);
        expect(!solve(twice), "must5_identical_rectangle_rejected");
    }
    { // MUST 7: one validation pass keeps the original error precedence.
        auto p = slab();
        p.sources.push_back({{0, 0, 0}, {.02, .01, .001}, 1});      // outside the domain
        p.surface_sources.push_back({{0, 0, 0}, {.02, .01, 0}, 1}); // also outside
        auto r = solve(p);
        expect(!r && r.error().path == "sources", "must7_user_source_error_first");
        auto q = slab();
        q.surface_sources.push_back({{0, 0, .0005}, {.01, .01, .0005}, 1});
        auto s = solve(q);
        expect(!s && s.error().path == "surface_source", "must7_surface_error_kept");
        auto t = slab();
        t.sources.push_back({{0, 0, 0}, {.01, .01, .001}, -1});
        t.surface_sources.push_back({{0, 0, 0}, {.01, .01, 0}, 1});
        auto u = solve(t);
        expect(!u && u.error().path == "sources", "must7_user_power_error_first");
        auto many = slab();
        many.sources.assign(detail::max_sources, {{0, 0, 0}, {.01, .01, .001}, 0});
        many.surface_sources.push_back({{0, 0, 0}, {.01, .01, 0}, 1});
        auto m = solve(many);
        expect(!m && m.error().path == "solve", "must7_count_limit_includes_surface_sources");
        auto fine = slab();
        fine.surface_sources.push_back({{0, 0, 0}, {.01, .01, 0}, 30});
        detail::Timing timing;
        auto timed = detail::solve_impl(fine, {}, &timing);
        expect(bool(timed) && std::count_if(timing.samples.begin(),
                                            timing.samples.end(),
                                            [](const auto& sample) {
                                                return std::string_view(sample.stage) == "validate";
                                            }) == 1,
               "must7_one_validate_sample");
    }
    std::cout << "REVIEW-0d112d81 failures=" << failures << std::endl;
    return failures ? 47 : 0;
}
