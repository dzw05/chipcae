#include "boundary.hpp"
#include "limits.hpp"
#include "source.hpp"
#include "surface.hpp"

#include <cmath>
#include <exception>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>

namespace chipcae::solvers::struct_thermal {
namespace detail {
namespace {
bool positive(double x) {
    return x > 0 && std::isfinite(x);
}

// Source checks share one intersection budget across user and surface-converted sources.
std::optional<mesh::Error>
validate_sources(const Problem& p, std::size_t first, std::size_t& remaining) {
    const Field* axes[] = {&p.x, &p.y, &p.z};
    for (std::size_t n = first; n < p.sources.size(); ++n) {
        const auto& s = p.sources[n];
        for (int d = 0; d < 3; ++d)
            if (!(s.lo[d] >= axes[d]->front() && s.hi[d] <= axes[d]->back() && s.lo[d] < s.hi[d]))
                return mesh::Error{"sources", "source must have positive volume inside the domain"};
        Patch patch(p, s);
        auto count = std::size_t(patch.x.end - patch.x.begin) * (patch.y.end - patch.y.begin) *
                     (patch.z.end - patch.z.begin);
        if (count > remaining)
            return mesh::Error{"sources", "too many source intersections"};
        remaining -= count;
        const auto density = patch.density;
        if (!(s.watts >= 0 && std::isfinite(s.watts) && std::isfinite(density)) ||
            (s.watts > 0 && !(density > 0)))
            return mesh::Error{"sources", "invalid power or volume"};
    }
    return {};
}

// Everything except the sources; validate_sources() checks those.
std::optional<mesh::Error> validate_problem(const Problem& p, const Options& o) {
    if (!Kokkos::is_initialized() || Kokkos::is_finalized())
        return mesh::Error{"runtime", "Kokkos must be active"};
    const Field* axes[] = {&p.x, &p.y, &p.z};
    if (o.blocks[0] <= 0 || o.blocks[1] <= 0 || o.blocks[2] != 1 ||
        !dimensions(
            p.x.size() - 1, p.y.size() - 1, p.z.size() - 1, o.max_cells, o.blocks[0], o.blocks[1]))
        return mesh::Error{"grid", "invalid dimensions or block layout, or storage limit exceeded"};
    if (p.materials.empty() || p.materials.size() > o.max_cells || p.sources.size() > max_sources ||
        o.max_iterations > 10000 ||
        (o.op != Operator::stencil && o.op != Operator::sparse && o.op != Operator::matrix_free))
        return mesh::Error{"solve", "invalid operator or count limit exceeded"};
    for (auto axis : axes)
        if (!valid_axis(*axis))
            return mesh::Error{"grid", "non-increasing or invalid axis"};
    if (!positive(p.bottom_K) || !positive(p.ambient_K) || !positive(p.h) || o.max_iterations <= 0)
        return mesh::Error{"solve", "expected positive Kelvin, Robin h and iteration budget"};
    if (p.material.size() != (p.x.size() - 1) * (p.y.size() - 1) * (p.z.size() - 1))
        return mesh::Error{"material", "one material index per cell required"};
    for (const auto& m : p.materials) {
        if (m.tensor != Tensor::scalar && m.tensor != Tensor::diag3)
            return mesh::Error{"materials", "UNSUPPORTED tensor for cc_struct_tpfa/1"};
        if (!positive(m.k[0]) ||
            (m.tensor == Tensor::diag3 && (!positive(m.k[1]) || !positive(m.k[2]))))
            return mesh::Error{"materials", "invalid conductivity"};
    }
    for (auto id : p.material)
        if (id >= p.materials.size())
            return mesh::Error{"material", "unknown index"};
    if (auto e = validate_boundaries(p))
        return e;
    if (!fits_levels(p, o))
        return mesh::Error{"grid", "multigrid storage limit exceeded"};
    return {};
}

constexpr std::size_t max_source_intersections = 25000000;

void collect(const Level& a, V source, V rhs, V x, GlobalReduction& red, Result& r) {
    const auto& grid = a.grid;
    struct Output {
        V data;
        Field& field;
        const char* name;
        bool bottom = false;
    };
    const Output outputs[] = {{a.gx, r.op.gx, "collect_gx"},
                              {a.gy, r.op.gy, "collect_gy"},
                              {a.gz, r.op.gz, "collect_gz"},
                              {a.gz, r.op.bottom, "collect_bottom", true},
                              {source, r.source_W, "collect_source"},
                              {rhs, r.rhs, "collect_rhs"},
                              {x, r.rise, "collect_rise"}};

    // vector::resize touches every page. Allocate independent fields together,
    // but keep mirrors and collective calls on the dispatch thread in order.
    Timer allocate(detailed(grid.timing), "collect_allocate");
    std::exception_ptr errors[std::size(outputs)];
    Kokkos::parallel_for("allocate outputs", HostRange(0, std::size(outputs)), [&](int i) {
        try {
            outputs[i].field.resize(grid.nx * grid.ny * (outputs[i].bottom ? 1 : grid.nz));
        } catch (...) {
            errors[i] = std::current_exception();
        }
    });
    for (const auto& error : errors)
        if (error)
            std::rethrow_exception(error);
    allocate.stop();
    for (const auto& out : outputs)
        grid.collect(out.data, out.field, red, out.name, out.bottom);
}
} // namespace

std::optional<mesh::Error> normalize_boundaries(Problem& p) {
    if (p.boundaries.empty() && !p.surface_sources.empty())
        return mesh::Error{"boundary", "surface sources require six explicit declarations"};
    if (p.boundaries.empty())
        p.boundaries = legacy_faces(p);
    return validate_boundaries(p);
}

void assemble(const Problem& p, Level& a, V source, V rhs, Operator op) {
    // Legacy direct callers use the same six-face defaults as solve_impl.
    if (p.boundaries.empty()) {
        Problem normalized = p;
        if (auto e = normalize_boundaries(normalized))
            throw std::invalid_argument(e->path + ": " + e->reason);
        assemble(normalized, a, source, rhs, op);
        return;
    }
    if (auto e = validate_boundaries(p))
        throw std::invalid_argument(e->path + ": " + e->reason);
    const auto& g = a.grid;
    Timer stage(detailed(g.timing), "axes");
    auto x = upload(p.x), y = upload(p.y), z = upload(p.z);
    stage.next("material_ids");
    // Transport integer ids exactly in a reusable scalar halo buffer.
    auto ids = op == Operator::matrix_free ? V("material ids", g.size) : a.tmp;
    auto host = Kokkos::create_mirror_view(ids);
    for (auto b : g.blocks)
        Kokkos::parallel_for("pack material ids", HostRange(0, b.columns()), [&](int c) {
            int col = b.x(c) * g.ny + b.y(c);
            std::copy_n(p.material.data() + col * g.nz, g.nz, host.data() + b.base(c));
        });
    stage.next("material_copy");
    Kokkos::deep_copy(ids, host);
    stage.next("material_halo");
    g.halo->update(ids);
    stage.next("material_table");
    std::vector<Conductivity> table;
    table.reserve(p.materials.size());
    for (auto m : p.materials) {
        if (m.tensor == Tensor::scalar)
            m.k.fill(m.k[0]);
        table.push_back({{m.k[0], m.k[1], m.k[2]}});
    }
    auto materials = upload(table);
    stage.stop();
    // Launch over clipped ranges in input order. Overlapping sources add
    // deterministically, with no per-cell search or atomic scatter.
    for (const auto& s : p.sources) {
        Timer inject(detailed(g.timing), "inject");
        Patch patch(p, s);
        for (auto b : g.blocks) {
            int i0 = std::max(b.x0, patch.x.begin), j0 = std::max(b.y0, patch.y.begin);
            int ni = std::min(b.x1, patch.x.end) - i0, nj = std::min(b.y1, patch.y.end) - j0;
            if (ni <= 0 || nj <= 0)
                continue;
            Kokkos::parallel_for(
                "inject volume", ni * nj, KOKKOS_LAMBDA(int c) {
                    int i = i0 + c / nj, j = j0 + c % nj;
                    double area = patch.x.length(x(i), x(i + 1)) * patch.y.length(y(j), y(j + 1));
                    for (int k = patch.z.begin; k < patch.z.end; ++k) {
                        double volume = area * patch.z.length(z(k), z(k + 1));
                        source(b.base(i, j) + k) += volume * patch.density;
                    }
                });
        }
    }
    Timer tpfa(detailed(g.timing), "tpfa");
    auto gx = a.gx, gy = a.gy, gz = a.gz;
    Flux flux{{x, y, z}, ids, materials, p.h, {}};
    for (int side = 0; side < 6; ++side)
        flux.boundary[side] = p.boundaries[side];
    if (op == Operator::matrix_free)
        a.flux = flux;
    double reference = p.bottom_K;
    int nx = g.nx, ny = g.ny, nz = g.nz;
    for (auto b : g.blocks)
        Kokkos::parallel_for(
            "assemble TPFA", b.columns(), KOKKOS_LAMBDA(int c) {
                int i = b.x(c), j = b.y(c);
                double dx = x(i + 1) - x(i), dy = y(j + 1) - y(j);
                auto q = b.base(c);
                for (int k = 0; k < b.nz; ++k) {
                    auto t = q + k;
                    double dz = z(k + 1) - z(k);
                    gx(t) = flux.g(0, i, t, b.stride(), dy * dz, true);
                    gy(t) = flux.g(1, j, t, b.nz + 2, dx * dz, true);
                    if (k == 0)
                        gz(t - 1) = flux.g(2, k, t, 1, dx * dy, false);
                    gz(t) = flux.g(2, k, t, 1, dx * dy, true);
                    rhs(t) = source(t);
                    int pos[3] = {i, j, k};
                    int count[3] = {nx, ny, nz};
                    double areas[3] = {dy * dz, dx * dz, dx * dy};
                    int strides[3] = {b.stride(), b.nz + 2, 1};
                    if (i == 0)
                        gx(t - b.stride()) = flux.g(0, i, t, b.stride(), dy * dz, false);
                    if (j == 0)
                        gy(t - b.nz - 2) = flux.g(1, j, t, b.nz + 2, dx * dz, false);
                    for (int d = 0; d < 3; ++d)
                        for (int plus = 0; plus < 2; ++plus)
                            if (pos[d] == (plus ? count[d] - 1 : 0)) {
                                auto bc = flux.boundary[2 * d + plus];
                                if (bc.kind != BoundaryKind::adiabatic)
                                    rhs(t) += flux.g(d, pos[d], t, strides[d], areas[d], plus) *
                                              (bc.temperature_K - reference);
                            }
                }
            });
}

// Finite user inputs can still produce unrepresentable areas or powers.
// Check before forming the hierarchy, including on the zero-RHS path.
bool representable(const Level& a, V rhs, GlobalReduction& red) {
    auto x = a.gx, y = a.gy, z = a.gz;
    int nx = a.grid.nx, ny = a.grid.ny;
    int invalid = 0;
    for (auto b : a.grid.blocks) {
        int count = 0;
        Kokkos::parallel_reduce(
            "check coefficients",
            b.columns(),
            KOKKOS_LAMBDA(int c, int& bad) {
                auto q = b.base(c);
                bool ok = z(q - 1) >= 0 && Kokkos::isfinite(z(q - 1));
                for (int k = 0; k < b.nz; ++k) {
                    auto t = q + k;
                    ok = ok && (b.x(c) + 1 == nx || x(t) > 0) && (b.y(c) + 1 == ny || y(t) > 0) &&
                         (k + 1 == b.nz ? z(t) >= 0 : z(t) > 0) &&
                         Kokkos::isfinite(x(t) + y(t) + z(t)) && Kokkos::isfinite(rhs(t));
                }
                if (!ok)
                    ++bad;
            },
            count);
        invalid += count;
    }
    V flag("invalid column count", 1);
    Kokkos::deep_copy(flag, double(invalid));
    return red.sum(flag) < .5;
}
} // namespace detail

mesh::Expected<Problem> mapped_problem(Tensor kind,
                                       const Field& x,
                                       const Field& y,
                                       const Field& z,
                                       std::span<const Triple> materials,
                                       std::span<const std::uint32_t> material,
                                       std::span<const std::uint8_t> direction,
                                       std::size_t direction_count,
                                       std::size_t max_cells) {
    using namespace detail;
    if (kind != Tensor::scalar && kind != Tensor::diag3)
        return mesh::Error{"mapping", "UNSUPPORTED tensor kind"};
    if (!dimensions(x.size() - 1, y.size() - 1, z.size() - 1, max_cells) || !valid_axis(x) ||
        !valid_axis(y) || !valid_axis(z))
        return mesh::Error{"mapping", "invalid grid or storage limit exceeded"};
    auto cells = (x.size() - 1) * (y.size() - 1) * (z.size() - 1);
    if (materials.empty() || materials.size() > max_cells || material.size() != cells ||
        direction.size() != cells)
        return mesh::Error{"mapping", "invalid table or projection size"};
    for (const auto& k : materials) {
        if (!positive(k[0]) || !positive(k[1]) || !positive(k[2]))
            return mesh::Error{"mapping", "invalid conductivity"};
        auto [low, high] = std::minmax_element(k.begin(), k.end());
        if (kind == Tensor::scalar && *low < *high)
            return mesh::Error{"mapping", "scalar must repeat k"};
    }
    for (auto id : material)
        if (id >= materials.size())
            return mesh::Error{"mapping", "unknown material"};
    auto count =
        std::count_if(direction.begin(), direction.end(), [](auto flag) { return flag != 0; });
    if (std::size_t(count) != direction_count)
        return mesh::Error{"mapping", "direction count mismatch"};
    Problem p;
    p.x = x;
    p.y = y;
    p.z = z;
    p.direction.assign(direction.begin(), direction.end());
    p.material.assign(material.begin(), material.end());
    p.materials.reserve(materials.size());
    for (auto k : materials)
        p.materials.push_back({kind, k});
    return p;
}

mesh::Expected<Result> solve(const Problem& input, const Options& o) {
    return detail::solve_impl(input, o, nullptr);
}

mesh::Expected<Result> detail::solve_impl(const Problem& input, const Options& o, Timing* timing) {
    Problem p = input;
    // Preserve legacy solve errors before validating derived faces in validate_problem.
    if (p.boundaries.empty() && p.surface_sources.empty())
        p.boundaries = detail::legacy_faces(p);
    else if (auto e = detail::normalize_boundaries(p))
        return *e;
    // One validation pass: the problem and user sources first (original error
    // precedence), then only the surface-converted sources appended below.
    Timer stage(timing, "validate");
    if (auto e = validate_problem(p, o))
        return *e;
    std::size_t remaining = max_source_intersections;
    if (auto e = validate_sources(p, 0, remaining))
        return *e;
    const std::size_t user_sources = p.sources.size();
    bool anchored = std::any_of(p.boundaries.begin(), p.boundaries.end(), [](auto bc) {
        return bc.kind != BoundaryKind::adiabatic;
    });
    if (!anchored)
        return mesh::Error{"boundary",
                           p.sources.empty() && p.surface_sources.empty()
                               ? "singular all-adiabatic problem"
                               : "all-adiabatic problem with source rejected"};
    for (std::size_t n = 0; n < p.surface_sources.size(); ++n) {
        const auto& s = p.surface_sources[n];
        for (std::size_t m = 0; m < n; ++m)
            if (s.lo == p.surface_sources[m].lo && s.hi == p.surface_sources[m].hi)
                return mesh::Error{"surface_source", "duplicate rectangle"};
        auto volume = detail::surface_volume(p, s);
        if (!volume)
            return volume.error();
        p.sources.push_back(volume.value()); // inject exactly once
    }
    if (p.sources.size() > max_sources)
        return mesh::Error{"solve", "invalid operator or count limit exceeded"};
    if (auto e = validate_sources(p, user_sources, remaining))
        return *e;
    stage.stop();
    LocalHalo local(detailed(timing));
    OrderedSum ordered(detailed(timing));
    HaloExchange& halo = o.halo ? *o.halo : local;
    GlobalReduction& red = o.reduction ? *o.reduction : ordered;
    Result r;
    r.reference_K = p.bottom_K;
    Timer phase(timing, "fine_setup");
    {
        Grid finest(int(p.x.size() - 1),
                    int(p.y.size() - 1),
                    int(p.z.size() - 1),
                    o.blocks[0],
                    o.blocks[1],
                    halo,
                    timing);
        Timer views(timing, "views", 0);
        Level a(std::move(finest));
        views.next("extra_fields");
        auto& grid = a.grid;
        V source = zero_field("source", grid.size), rhs = zero_field("rhs", grid.size),
          x = zero_field("temperature rise", grid.size);
        views.stop();
        phase.next("assemble");
        assemble(p, a, source, rhs, o.op);
        phase.next("representable");
        if (!representable(a, rhs, red))
            return mesh::Error{"assembly", "unrepresentable conductance or load"};
        phase.next("pcg");
        if (!pcg(p, o, a, rhs, x, r, halo, red)) {
            std::ostringstream message;
            message << "breakdown or true residual gate failed after " << r.iterations
                    << " iterations";
            if (r.true_relative_residual > 0)
                message << ", rel=" << r.true_relative_residual;
            return mesh::Error{"pcg", message.str()};
        }
        phase.next("collect");
        collect(a, source, rhs, x, red, r);
        phase.next("release");
    }
    phase.next("audit");
    return audit(p, o, std::move(r), timing);
}
} // namespace chipcae::solvers::struct_thermal
