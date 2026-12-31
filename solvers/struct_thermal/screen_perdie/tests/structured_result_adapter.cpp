#include <Kokkos_Core.hpp>
#include <chipcae/solvers/struct_thermal/screen_perdie/structured_result_adapter.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace chipcae::solvers::struct_thermal::screen_perdie::v1;

namespace {
void check(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(what);
}
bool near(double actual, double expected) {
    return std::isfinite(actual) && std::abs(actual - expected) <= 1e-10;
}
} // namespace

int main() try {
    Kokkos::ScopeGuard guard;
    const std::vector<double> x{0, 1e-6, 3e-6}, y{0, 2e-6, 5e-6, 9e-6}, z{0, 1e-6};
    // Analytic piecewise-constant field supplied on a non-square grid in ijk order.
    const std::vector<double> rise{10, 20, 30, 40, 50, 60}, watts{1, 2, 3, 0, 0, 0};
    const double reference = 310, ambient = 300;
    const std::vector<StructuredCellBindingV1> cell{
        {7, 80}, {7, 20}, {7, 90}, {8, 40}, {8, 10}, {8, 60}};
    const std::vector<StructuredRegionDescriptorV1> region{
        {8, "D2", "L2", "silicon", "Si-B", {x[1], y[0], z[0]}, {x[2], y[3], z[1]}},
        {7, "D1", "L1", "silicon", "Si-A", {x[0], y[0], z[0]}, {x[1], y[3], z[1]}}};
    const std::vector<Source> sources{{"D1", 6, {}}, {"D2", 0, {}}};
    const StructuredResultViewV1 input{
        x, y, z, rise, watts, reference, ambient, cell, region, sources};
    auto a = normalize_structured_result(input);
    check(a.field.has_value(), "failed original analytic input");
    const auto& f = *a.field;
    check(f.shape == std::array<Id, 3>{2, 3, 1}, "shape");
    check(f.temperature == std::vector<double>{320, 350, 330, 360, 340, 370}, "ijk transpose");
    check(f.source_W == std::vector<double>{1, 0, 2, 0, 3, 0}, "assembled W transpose");
    check(f.region == std::vector<Id>{7, 8, 7, 8, 7, 8}, "original region transpose");
    check(f.parts.at(f.part.at(4)).elem_gid == 90 && f.parts.at(f.part.at(4)).cv_id == 4,
          "native ID retained");
    check(near(f.ambient_C, 26.85), "Kelvin to Celsius ambient");
    check(rise == std::vector<double>{10, 20, 30, 40, 50, 60}, "input modified");
    auto moved = input;
    const std::vector<double> rise2{45, 20, 25, 40, 50, 60};
    moved.rise = rise2;
    auto b = normalize_structured_result(moved);
    check(b.field.has_value(), "changed field");
    const auto d = diagnose_supplied_snapshots(f.view(), b.field->view(), "D1");
    check(d.diagnostic && near(d.diagnostic->peak_delta_K, 15) && d.diagnostic->old_point_delta_K &&
              near(*d.diagnostic->old_point_delta_K, -5) && d.diagnostic->additional_solves == 0 &&
              d.diagnostic->status == "UNVERIFIED",
          "old point and peak deltas");

    // Every rejection uses an unchanged valid input except for the named defect.
    auto bad = input;
    bad.reference_K.reset();
    check(normalize_structured_result(bad).error.code == "REFERENCE_MISSING", "missing reference");
    bad = input;
    bad.ambient_K = 0;
    check(!normalize_structured_result(bad).field, "zero ambient");
    bad = input;
    bad.cells = std::span(cell).first(5);
    check(!normalize_structured_result(bad).field, "truncated binding");
    auto broken = cell;
    broken[0].elem_gid = broken[1].elem_gid;
    bad = input;
    bad.cells = broken;
    check(!normalize_structured_result(bad).field, "duplicate element identity");
    broken = cell;
    broken[0].native_region_id = 99;
    bad.cells = broken;
    check(!normalize_structured_result(bad).field, "unknown region");
    broken[0].native_region_id = 8;
    check(!normalize_structured_result(bad).field, "wrong region geometry");
    auto no_side = region;
    no_side[1].side.clear();
    bad = input;
    bad.regions = no_side;
    check(!normalize_structured_result(bad).field, "missing explicit material side");

    const Key probe_key{"analytic-before", "D1", "design", {0.5, 7, 0.5}, "Si-A", "cv-cell/1"};
    const Request probe{probe_key, "analytic"};
    const auto failure = summarize_dies(f.view(), std::span(&probe, 1), std::cout);
    if (failure)
        throw std::runtime_error(failure->code + " " + failure->reason);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
