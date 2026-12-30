#include "../src/limits.hpp"
#include "../src/source.hpp"
#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <Kokkos_Core.hpp>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <source_location>
#include <sstream>
#include <stdexcept>
using namespace chipcae::solvers::struct_thermal;
void check(bool ok, std::source_location loc = std::source_location::current()) {
    if (!ok)
        throw std::runtime_error("RB1 regression failed at " + std::to_string(loc.line()));
}
// Inspect physical boundary slots on every level, before halo exchange.
// A converged fine-grid solution alone cannot detect a faulty preconditioner.
struct BoundaryHalo : HaloExchange {
    detail::LocalHalo local{nullptr};
    double expected;
    bool z_axis;
    mutable int inspected = 0;
    explicit BoundaryHalo(double g, bool z = false) : expected(g), z_axis(z) {}
    bool owns(int id) const override { return local.owns(id); }
    struct Plan : HaloExchange::Plan {
        const BoundaryHalo& owner;
        std::vector<Block> blocks;
        std::unique_ptr<HaloExchange::Plan> inner;
        Plan(const BoundaryHalo& o, std::span<const Block> b, std::unique_ptr<HaloExchange::Plan> p)
            : owner(o), blocks(b.begin(), b.end()), inner(std::move(p)) {}
        void update(DeviceField field) const override {
            if (field.label() == (owner.z_axis ? "gz" : "gx")) {
                auto host = Kokkos::create_mirror_view_and_copy(Kokkos::HostSpace(), field);
                double sum = 0;
                for (auto b : blocks)
                    if (owner.z_axis) {
                        for (int col = 0; col < b.columns(); ++col)
                            sum += host(b.base(col) - 1);
                    } else if (b.x0 == 0)
                        for (int j = b.y0; j < b.y1; ++j)
                            for (int k = 0; k < b.nz; ++k)
                                sum += host(b.base(0, j) + k - b.stride());
                check(std::abs(sum - owner.expected) < 1e-10);
                ++owner.inspected;
            }
            inner->update(field);
        }
    };
    std::unique_ptr<HaloExchange::Plan> bind(std::span<const Block> b, int nx, int ny) override {
        return std::make_unique<Plan>(*this, b, local.bind(b, nx, ny));
    }
};
// One 10 mm slab with its opposite face fixed at 300 K. For the original
// empty-boundary API the convective face is always +z.
static bool robin_slab(int side, double h, Operator op) {
    Problem p;
    const int wall = side < 0 ? 5 : side;
    Triple size{.5, .5, .5};
    size[wall / 2] = .01;
    p.x = {0, size[0]};
    p.y = {0, size[1]};
    p.z = {0, size[2]};
    p.materials = {{Tensor::scalar, {.1, .1, .1}}};
    p.material = {0};
    p.sources = {{{0, 0, 0}, size, 1000}};
    p.h = h;
    if (side >= 0) {
        p.boundaries.assign(6, {BoundaryKind::adiabatic, 0, 0});
        p.boundaries[wall ^ 1] = {BoundaryKind::fixed, 300, 0};
        p.boundaries[wall] = {BoundaryKind::convective, 300, h};
    }
    Options options;
    options.op = op;
    int hits = 0;
    double rise = 0, power = 0;
    options.face = [&](const Face& f) {
        if (f.side == wall + 1) {
            ++hits;
            rise = f.rise;
            power = f.out_W;
        }
    };
    auto result = solve(p, options);
    // Parallel paths to the two sinks. Derive the film drop from the heat split.
    const double expected = 1000 / (2 + 20 / h);
    std::cout << "slab side=" << side << " h=" << h << " op=" << int(op) << " ";
    if (!result) {
        std::cout << result.error().path << ": " << result.error().reason << std::endl;
        return false;
    }
    const auto& r = result.value();
    std::cout << "robin_W=" << r.balance.max_robin_error_W << " global_W=" << r.balance.global_W
              << std::endl;
    return hits == 1 && std::abs(power - expected) < 1e-9 &&
           std::abs(.25 * h * rise - expected) < 1e-8 &&
           std::abs(5 * r.rise.at(0) + expected - 1000) < 1e-9 &&
           r.balance.max_robin_error_W < 1e-8 && std::abs(r.balance.global_W) < 1e-9;
}

int main(int argc, char** argv) {
    Kokkos::ScopeGuard guard(argc, argv);
    Problem p;
    p.x = {0, .01};
    p.y = {0, .01};
    p.z = {0, .001, .002, .003};
    p.materials = {{Tensor::scalar, {10, 0, 0}}};
    p.material = {0, 0, 0};
    p.boundaries.resize(6, {BoundaryKind::adiabatic, 0, 0});
    check(!solve(p));
    p.surface_sources.push_back({{0, 0, 0}, {.01, .01, 0}, 30});
    check(!solve(p));
    p.boundaries[5] = {BoundaryKind::convective, 298.15, 1000};
    // Collect independent third-round failures so one rejection cannot hide another.
    int failures = 0;
    auto expect = [&](bool ok, const std::string& name) {
        std::cout << "R3 " << name << (ok ? " PASS" : " FAIL") << std::endl;
        failures += !ok;
    };
    for (auto op : {Operator::stencil, Operator::sparse, Operator::matrix_free})
        for (double h : {1000., 1e7, 1e8})
            for (int side = -1; side < 6; ++side)
                expect(robin_slab(side, h, op), "Robin slab");
    // Compare counts without constructing axes or allocating the 2^64 cells.
    expect(!detail::matches_cell_count(1u << 22, 1u << 21, 1u << 21, 0),
           "reject wrapped cell count");
    expect(detail::matches_cell_count(2, 3, 4, 24), "ordinary cell count");
    // A 0.5 um copper layer with a 1 W volume source and 300 K reference.
    Problem thin;
    thin.x = thin.y = {0, .02};
    thin.z = {0, 5e-7};
    thin.materials = {{Tensor::scalar, {400, 400, 400}}};
    thin.material = {0};
    thin.sources = {{{0, 0, 0}, {.02, .02, 5e-7}, 1}};
    thin.bottom_K = thin.ambient_K = 300;
    thin.h = 20;
    auto copper = solve(thin);
    if (copper) {
        const auto& r = copper.value();
        std::cout.precision(17);
        std::cout << "thin rise_K=" << r.rise.at(0) << " global_W=" << r.balance.global_W
                  << " robin_W=" << r.balance.max_robin_error_W << std::endl;
        const double rise = 1. / (640000. + .0004 / (2.5e-7 / 400 + 1. / 20));
        expect(std::abs(r.rise.at(0) - rise) < 1e-12 && std::abs(r.balance.global_W) < 1e-9,
               "thin copper balance");
    } else {
        std::cout << copper.error().path << ": " << copper.error().reason << std::endl;
        expect(false, "thin copper balance");
    }
    for (int invalid = 0; invalid < 16; ++invalid) {
        auto bad = p;
        auto& s = bad.surface_sources[0];
        if (invalid < 4) { // zero and reversed extent, in either horizontal axis
            int d = invalid / 2;
            s.hi[d] = invalid % 2 ? -.001 : s.lo[d];
        } else if (invalid < 8) { // outside either end of either horizontal axis
            int d = (invalid - 4) / 2;
            if (invalid % 2)
                s.hi[d] = .011;
            else
                s.lo[d] = -.001;
        } else if (invalid < 12) {
            int d = (invalid - 8) / 2;
            if (invalid % 2)
                s.hi[d] = std::numeric_limits<double>::infinity();
            else
                s.lo[d] = std::numeric_limits<double>::quiet_NaN();
        } else {
            const double powers[] = {0,
                                     -1,
                                     std::numeric_limits<double>::infinity(),
                                     std::numeric_limits<double>::quiet_NaN()};
            s.watts = powers[invalid - 12];
        }
        expect(!solve(bad), "surface " + std::to_string(invalid));
        expect(!detail::solve_impl(bad, {}, nullptr),
               "internal surface " + std::to_string(invalid));
    }
    for (const auto* id : {"-1",
                           "-4294967296",
                           "4294967296",
                           "4294967297",
                           "9223372036854775808",
                           "18446744073709551615",
                           "99"}) {
        auto text =
            std::string(R"([{"name":"bad","lo":[0,0,0],"hi":[1,1,1],"material_id":)") + id + "}]";
        auto a = assembly_problem(p, text);
        expect(!a && a.error().path == "assembly" && a.error().reason == "unknown material",
               "material " + std::string(id));
    }
    detail::Timing timing;
    auto timed = detail::solve_impl(p, {}, &timing);
    expect(bool(timed), "timed solve");
    expect(std::count_if(timing.samples.begin(),
                         timing.samples.end(),
                         [](const auto& sample) {
                             return std::string_view(sample.stage) == "validate";
                         }) == 1,
           "one validate timing sample");
    auto bad_order = p;
    bad_order.boundaries[0] = {};
    bad_order.surface_sources[0].hi[2] = .0005;
    auto ordered = detail::solve_impl(bad_order, {}, nullptr);
    expect(!ordered && ordered.error().path == "boundary", "boundary before surface");
    for (auto op : {Operator::stencil, Operator::sparse, Operator::matrix_free}) {
        Options o;
        o.op = op;
        std::vector<Face> faces;
        o.face = [&](const Face& f) {
            check(std::isfinite(f.rise) && std::isfinite(f.out_W) &&
                  std::isfinite(f.neighbor_out_W));
            faces.push_back(f);
        };
        auto result = solve(p, o);
        if (!result)
            std::cerr << result.error().path << ": " << result.error().reason << "\n";
        check(bool(result));
        const auto& r = result.value();
        std::size_t adiabatic = 0;
        for (const auto& f : faces)
            if (f.side && p.boundaries[f.side - 1].kind == BoundaryKind::adiabatic) {
                ++adiabatic;
                check(std::abs(f.rise - r.rise[f.cell]) < 1e-10);
                check(std::abs(f.out_W) < 1e-10);
            }
        check(adiabatic == 13); // four lateral faces per CV and the bottom face
        std::cout << "R3 finite adiabatic callbacks PASS op=" << int(op) << std::endl;

        if (op == Operator::stencil && argc > 1) {
            std::ofstream out(argv[1]);
            write_audit_json(out, p, r);
        }
        check(std::abs(r.balance.injected_W - 30) < 3e-11);
        check(std::abs(r.balance.side_W[5] - 30) < 3e-11);
        for (int side = 0; side < 5; ++side)
            check(std::abs(r.balance.side_W[side]) < 3e-11);
        for (int k = 0; k < 3; ++k) {
            double expected = 298.15 + 30 / .0001 * (1. / 1000 + (.003 - (k + .5) * .001) / 10);
            check(std::abs(r.reference_K + r.rise[k] - expected) < 1e-9);
        }
        auto doubled = p;
        doubled.surface_sources[0].watts *= 2;
        auto wrong = solve(doubled, o);
        check(bool(wrong));
        // The 60 W solution balances physically, but the original 30 W receipt
        // must be rejected by the injected/input consistency gate.
        auto receipt = p;
        receipt.surface_sources.clear();
        receipt.sources.push_back({{0, 0, 0}, {.01, .01, .001}, 30});
        auto negative = wrong.value();
        negative.balance = {};
        negative.loads.clear();
        check(std::abs(wrong.value().balance.injected_W - 60) < 1e-9);
        auto rejected = detail::audit(receipt, {}, std::move(negative), nullptr);
        check(!rejected);
        check(rejected.error().reason == "heat balance failed");
        std::ostringstream out;
        write_field(out, p, r);
        check(out.str().find("cv_id") != std::string::npos);
    }
    // Exercise every orientation through a coarsened, partitioned grid.
    Problem lateral;
    lateral.x = lateral.y = lateral.z = {0, .001, .002, .003, .004};
    lateral.materials = p.materials;
    lateral.material.resize(64, 0);
    for (int side = 0; side < 6; ++side) {
        lateral.boundaries.assign(6, {BoundaryKind::adiabatic, 0, 0});
        lateral.boundaries[side] = {BoundaryKind::fixed, 310, 0};
        for (auto op : {Operator::stencil, Operator::sparse, Operator::matrix_free}) {
            Options o;
            o.op = op;
            o.blocks = {2, 2, 1};
            auto result = solve(lateral, o);
            check(bool(result));
            for (double rise : result.value().rise)
                check(std::abs(rise - 10) < 1e-7);
        }
    }
    // Three coarsening steps, with both boundary types and nonzero power.
    for (bool z_axis : {false, true})
        for (auto kind : {BoundaryKind::fixed, BoundaryKind::convective}) {
            Problem multi;
            for (int i = 0; i <= 8; ++i)
                multi.x.push_back(i * .001);
            multi.y = multi.x;
            multi.z = {0, .001};
            multi.materials = p.materials;
            multi.material.resize(64, 0);
            multi.boundaries.assign(6, {BoundaryKind::adiabatic, 0, 0});
            multi.boundaries[z_axis ? 4 : 0] = {kind, 300, 1000};
            multi.sources.push_back({{0, 0, 0}, {.008, .008, .001}, .001});
            BoundaryHalo halo((z_axis ? 64 : 8) * .000001 /
                                  (.0005 / 10 + (kind == BoundaryKind::convective ? 1. / 1000 : 0)),
                              z_axis);
            Options options;
            options.halo = &halo;
            auto r = solve(multi, options);
            if (z_axis)
                check(halo.inspected >=
                      3); // gz is exchanged before each aggregation, not on the last level.
            else
                check(halo.inspected >= 4);
            check(bool(r));
            check(r.value().levels >= 4);
            check(std::abs(r.value().balance.side_W[z_axis ? 4 : 0] - .001) < 1e-9);
            std::cout << "multilevel boundary passed\n";
        }
    // Direct internal entry must share surface-source preparation with solve.
    auto legacy_surface = p;
    legacy_surface.boundaries.clear();
    check(!detail::solve_impl(legacy_surface, {}, nullptr));
    auto internal_surface = detail::solve_impl(p, {}, nullptr);
    check(bool(internal_surface));
    check(std::abs(internal_surface.value().balance.injected_W - 30) < 1e-9);
    for (double invalid :
         {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        auto bad = p;
        bad.boundaries[5].temperature_K = invalid;
        check(!solve(bad));
        check(!detail::solve_impl(bad, {}, nullptr));
        bad.boundaries[5].temperature_K = 298.15;
        bad.boundaries[5].h = invalid;
        check(!solve(bad));
        check(!detail::solve_impl(bad, {}, nullptr));
    }
    auto undeclared = p;
    undeclared.boundaries[0] = {};
    auto good = solve(p);
    check(bool(good));
    // A valid result must not let a surface source inherit legacy boundaries on export.
    auto legacy_volume = legacy_surface;
    legacy_volume.surface_sources.clear();
    legacy_volume.sources.push_back({{0, 0, 0}, {.01, .01, .001}, 1});
    auto volume_result = solve(legacy_volume);
    check(bool(volume_result));
    for (auto writer : {write_field, write_audit_json}) {
        const std::string name = writer == write_field ? "field" : "json";
        std::ostringstream rejected, accepted;
        writer(rejected, legacy_surface, good.value());
        expect(rejected.fail() && rejected.str().empty(),
               name + " surface missing faces fail=" + std::to_string(rejected.fail()) +
                   " bytes=" + std::to_string(rejected.str().size()));
        writer(accepted, legacy_volume, volume_result.value());
        expect(accepted.good() && !accepted.str().empty(), name + " legacy volume export");
    }
    auto bad_audit = detail::audit(undeclared, {}, Result(good.value()), nullptr);
    check(!bad_audit);
    check(bad_audit.error().path == "boundary");
    std::ostringstream undeclared_json;
    write_audit_json(undeclared_json, undeclared, good.value());
    check(undeclared_json.fail());
    for (int invalid = 0; invalid < 5; ++invalid) {
        auto grid = p;
        auto field = good.value();
        if (invalid == 0)
            field.rise.clear();
        if (invalid == 1)
            field.rise.pop_back();
        if (invalid == 2)
            grid.x = {.01, 0};
        if (invalid == 3)
            grid.material.clear();
        if (invalid == 4)
            grid.z.clear();
        for (auto writer : {write_field, write_audit_json}) {
            std::ostringstream out;
            writer(out, grid, field);
            check(out.fail() && out.str().empty());
        }
    }
    // Export must reject corrupt flux receipts before writing any bytes.
    for (double invalid :
         {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        for (int side = 0; side < 6; ++side) {
            auto corrupt = good.value();
            corrupt.balance.side_W[side] = invalid;
            for (auto writer : {write_field, write_audit_json}) {
                std::ostringstream out;
                writer(out, p, corrupt);
                expect(out.fail() && out.str().empty(), "nonfinite exported side flux");
            }
        }
    }
    auto outside_surface = p;
    outside_surface.surface_sources[0].lo[0] = -.001;
    std::ostringstream outside_json;
    write_audit_json(outside_json, outside_surface, good.value());
    expect(outside_json.fail() && outside_json.str().empty(), "exported surface outside domain");
    std::ostringstream explicit_profile;
    write_audit_json(explicit_profile, p, good.value());
    expect(explicit_profile.str().find("synthetic_explicit_boundaries") != std::string::npos,
           "explicit boundary validation profile");
    auto bad_grid = p;
    bad_grid.x = {.01, 0};
    check(!assembly_problem(bad_grid, "[]"));
    auto result = solve(p);
    check(bool(result));
    std::ostringstream valid_json;
    write_audit_json(valid_json, p, result.value());
    check(!valid_json.fail());
    auto hi = valid_json.str().find("\"hi_m\"");
    check(hi != std::string::npos);
    auto coordinates = valid_json.str().substr(valid_json.str().find('[', hi) + 1);
    std::replace(coordinates.begin(), coordinates.end(), ',', ' ');
    std::istringstream xyz(coordinates);
    double x, y, z;
    check(bool(xyz >> x >> y >> z));
    check(std::abs(z - p.z[1]) < 1e-10);
    auto invalid_h = p;
    invalid_h.boundaries[5].h = 0;
    check(!detail::solve_impl(invalid_h, {}, nullptr));
    auto short_boundary = p;
    short_boundary.boundaries.clear();
    check(!detail::audit(short_boundary, {}, Result(result.value()), nullptr));
    std::ostringstream invalid_json;
    write_audit_json(invalid_json, p, Result{});
    check(invalid_json.fail());
    auto twice = p;
    twice.surface_sources.push_back(p.surface_sources[0]);
    check(!solve(twice));
    p.boundaries[0] = {};
    check(!solve(p));
    p.boundaries.pop_back();
    check(!solve(p));
    p.materials.push_back({Tensor::scalar, {2, 0, 0}});
    auto a = assembly_problem(
        p, R"([{"name":"chip","lo":[0,0,0],"hi":[0.01,0.01,0.001],"material_id":1}])");
    check(bool(a));
    check(a.value().material[0] == 1 && a.value().material[1] == 0);
    check(!assembly_problem(p, R"([{"name":"bad","lo":[0,0,0],"hi":[1,1,1],"material_id":99}])"));
    check(failures == 0);
    std::cout << "RB1: analytic, 30W balance, singular, missing, duplicate and assembly passed\n";
}
