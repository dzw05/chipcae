#include <Kokkos_Core.hpp>
#include <algorithm>
#include <chipcae/solvers/struct_thermal/screen_perdie/structured_result_adapter.hpp>
#include <chipcae/solvers/struct_thermal/thermal.hpp>
#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace solver = chipcae::solvers::struct_thermal;
namespace perdie_read = solver::screen_perdie::v1;

int main() try {
    Kokkos::ScopeGuard guard;
    solver::Problem p;
    // A real steady conductor solve with positive power, a non-square
    // horizontal grid, one z-cell, uniform source density and scalar k.
    p.x = {0, 1, 3};
    p.y = {0, 1, 2, 4};
    p.z = {0, 1};
    p.materials = {{solver::Tensor::scalar, {1, 1, 1}}};
    p.material.resize(6);
    p.bottom_K = 300;
    p.ambient_K = 310;
    p.h = 2;
    // 12 m³ at 1 W/m³. All horizontal cells have the same thermal equation.
    p.sources = {{{0, 0, 0}, {3, 4, 1}, 12}};
    const auto solved = solver::solve(p);
    if (!solved)
        throw std::runtime_error(solved.error().reason);
    const auto& r = solved.value();
    // Bottom conductance per area=2; top half-cell + Robin series=1.
    // Steady one-cell balance: 2(T-300) + (T-310)=1, so T=911/3 K.
    const double expected = 911.0 / 3;
    for (const double rise : r.rise)
        if (std::abs(rise + r.reference_K - expected) > 1e-8)
            throw std::runtime_error("analytical thermal field mismatch");

    // Explicit fixture mesh association. Production obtains these IDs from
    // original engineering mapping; this test does not claim such a mapping.
    const std::vector<perdie_read::StructuredCellBindingV1> cells{
        {7, 81}, {7, 22}, {7, 93}, {7, 44}, {7, 15}, {7, 66}};
    const std::vector<perdie_read::StructuredRegionDescriptorV1> regions{
        {7, "D", "L", "test-k", "test-side", {0, 0, 0}, {3, 4, 1}}};
    const std::vector<perdie_read::Source> sources{{"D", 12, {}}};
    const auto f = perdie_read::normalize_structured_result(
        {p.x, p.y, p.z, r.rise, r.source_W, r.reference_K, p.ambient_K, cells, regions, sources});
    if (!f.field)
        throw std::runtime_error(f.error.code + " " + f.error.reason);
    const auto& normalized = *f.field;
    if (!std::ranges::all_of(normalized.temperature,
                             [&](double t) { return std::abs(t - expected) <= 1e-8; }))
        throw std::runtime_error("adapter changed real solve temperature");
    double power = 0;
    for (const double w : normalized.source_W)
        power += w;
    if (std::abs(power - 12) > 1e-10)
        throw std::runtime_error("adapter changed real assembled W");
    std::ostringstream report;
    if (auto error = perdie_read::summarize_dies(normalized.view(), {}, report))
        throw std::runtime_error(error->code + " " + error->reason);
    std::cout << report.str() << '\n';
    if (report.str().find("UNVERIFIED") == std::string::npos)
        throw std::runtime_error("analytic solve was promoted to engineering acceptance");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
