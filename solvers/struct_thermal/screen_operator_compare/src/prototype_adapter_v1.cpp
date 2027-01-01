#include "backend_v1.hpp"
#include "core_build.hpp"
#include "grid.hpp"
#include "limits.hpp"
#include "source.hpp"

#include <fstream>
#include <stdexcept>
#include <sys/utsname.h>
#include <unistd.h>

// Private external symbols of the in-tree structured thermal core.
// The signatures and Level layout are checked by source hashes and linkage.
namespace chipcae::solvers::struct_thermal::detail {
void assemble(const Problem&, Level&, V, V, Operator);
bool representable(const Level&, V, GlobalReduction&);
} // namespace chipcae::solvers::struct_thermal::detail

namespace chipcae::screen_compare::v1 {
namespace n1 = solvers::struct_thermal;
namespace d = n1::detail;
static_assert(n1::method == "cc_struct_tpfa/1");
static_assert(std::is_same_v<Kokkos::DefaultExecutionSpace, Kokkos::OpenMP>);

IndexMap indices(std::size_t nx, std::size_t ny, std::size_t nz) {
    if (!d::dimensions(nx, ny, nz, n1::default_max_cells))
        return {"INPUT_INVALID", {}, {}};
    IndexMap m;
    m.status = "OK";
    m.forward.resize(nx * ny * nz);
    m.inverse.resize(m.forward.size());
    for (std::size_t j = 0; j < ny; ++j)
        for (std::size_t i = 0; i < nx; ++i)
            for (std::size_t k = 0; k < nz; ++k) {
                auto c = (j * nx + i) * nz + k, p = (i * ny + j) * nz + k;
                m.forward[c] = p;
                m.inverse[p] = c;
            }
    for (std::size_t i = 0; i < m.forward.size(); ++i)
        if (m.inverse.at(m.forward[i]) != i || m.forward.at(m.inverse[i]) != i)
            throw std::runtime_error("non-invertible CV mapping");
    return m;
}

namespace {
n1::Operator select_mode(std::string_view name) {
    if (name == "sparse")
        return n1::Operator::sparse;
    if (name == "stencil")
        return n1::Operator::stencil;
    if (name == "matrix_free")
        return n1::Operator::matrix_free;
    throw std::invalid_argument("unsupported N1 operator");
}

n1::Problem translate(const ComparisonInputV1& grid, const IndexMap& order) {
    n1::Problem p;
    p.x = grid.axes_m[0];
    p.y = grid.axes_m[1];
    p.z = grid.axes_m[2];
    p.bottom_K = grid.bottom_K;
    p.ambient_K = grid.ambient_K;
    p.h = grid.h_W_m2K;
    for (const auto& s : grid.sources)
        p.sources.push_back({s.lo_m, s.hi_m, s.watts});
    std::map<Triple, std::uint32_t> ids;
    for (auto cv : order.inverse) {
        const auto& k = grid.k_W_mK[cv];
        auto [it, inserted] = ids.emplace(k, p.materials.size());
        if (inserted) {
            auto [lo, hi] = std::minmax_element(k.begin(), k.end());
            p.materials.push_back({*lo < *hi ? n1::Tensor::diag3 : n1::Tensor::scalar, k});
        }
        p.material.push_back(it->second);
    }
    return p;
}

class CoreAdapter {
    n1::Problem p;
    n1::Options options;
    IndexMap order;
    d::Timing timing;
    d::OrderedSum reduction{nullptr};
    d::LocalHalo halo{nullptr};
    std::unique_ptr<d::Level> level;
    d::V source, rhs;
    Measurements& m;

    Field collect(d::V field, bool bottom = false) {
        // Grid::collect writes into caller-owned storage, including on the audit path.
        n1::Field values(bottom ? order.forward.size() / level->grid.nz : order.forward.size());
        level->grid.collect(field, values, reduction, "collect", bottom);
        Field out(values.size());
        const auto step = bottom ? p.z.size() - 1 : 1;
        for (std::size_t c = 0; c < out.size(); ++c)
            out[c] = values[order.forward[c * step] / step];
        return out;
    }

    void record_pc(const n1::Result& result) {
        m.operator_bytes = result.operator_bytes;
        std::string hierarchy;
        for (std::size_t i = 0; i < result.levels; ++i) {
            const auto& g = timing.levels[i];
            if (i)
                hierarchy += "/";
            hierarchy +=
                std::to_string(g.nx) + "x" + std::to_string(g.ny) + "x" + std::to_string(g.nz);
        }
        if (!m.hierarchy.empty() && hierarchy != m.hierarchy)
            throw std::runtime_error("hierarchy drift");
        m.hierarchy = hierarchy;
        for (auto sample : timing.samples) {
            const std::string_view name = sample.stage;
            if (name == "hierarchy") {
                ++m.pc_builds;
                m.pc_s += sample.seconds;
            } else if (name == "build_sparse") {
                ++m.sparse_builds;
                m.sparse_build_s += sample.seconds;
            }
        }
    }

public:
    explicit CoreAdapter(Measurements& measurements) : m(measurements) {}

    void prepare(const ComparisonInputV1& grid, std::string_view mode) {
        const auto start = Clock::now();
        level.reset();
        auto nx = grid.axes_m[0].size() - 1, ny = grid.axes_m[1].size() - 1,
             nz = grid.axes_m[2].size() - 1;
        order = indices(nx, ny, nz);
        p = translate(grid, order);
        options.op = select_mode(mode);
        options.measure_products = true;
        m.max_iterations = options.max_iterations;
        m.tolerance = 3e-10; // native fresh residual, not the recurrence trigger
        m.pc = "N1 GMG V-cycle z-line RB/BR, xy semi-coarsening, blocks=1x1x1";
        m.transfer = "filtered sum restriction / filtered constant prolongation";
        timing = {};
        level = std::make_unique<d::Level>(d::Grid(int(nx), int(ny), int(nz), 1, 1, halo, &timing));
        source = d::V("base source", level->grid.size);
        rhs = d::V("base rhs", level->grid.size);
        d::assemble(p, *level, source, rhs, options.op);
        if (!d::representable(*level, rhs, reduction))
            throw std::runtime_error("N1 assembly is not representable");
        Kokkos::fence();
        ++m.preparations;
        m.setup_s += elapsed(start);
    }

    void observe(Row& row) {
        auto& grid = row.actual;
        grid.axes_m = {p.x, p.y, p.z};
        grid.bottom_K = grid.reference_K = p.bottom_K;
        grid.ambient_K = p.ambient_K;
        grid.h_W_m2K = p.h;
        for (const auto& s : p.sources)
            grid.sources.push_back({s.lo, s.hi, s.watts});
        for (auto id : order.forward)
            grid.k_W_mK.push_back(p.materials[p.material[id]].k);
        row.cells = grid.k_W_mK.size();
        auto& g = row.conductance;
        g.positive = {collect(level->gx), collect(level->gy), collect(level->gz)};
        g.bottom = collect(level->gz, true);
        // N1 keeps Robin in the last +z slot. The contract reserves it for
        // a neighbor and records the boundary separately.
        const auto nz = p.z.size() - 1;
        for (std::size_t i = nz - 1; i < row.cells; i += nz)
            g.top.push_back(std::exchange(g.positive[2][i], 0.));
    }

    void verify_mode() const {
        auto& a = *level;
        // PCG constructs ELL7 after setting the negative halos. Exercise
        // the *same* prepared representation in this separate probe pass.
        auto actual = a.rows.extent(0)       ? n1::Operator::sparse
                      : a.flux.ids.extent(0) ? n1::Operator::matrix_free
                                             : n1::Operator::stencil;
        if (actual != options.op)
            throw std::runtime_error("operator substitution");
    }

    void apply(const Field& x, Row& row) {
        verify_mode();
        auto& a = *level;
        d::V in("probe", a.grid.size), out("product", a.grid.size);
        auto host = Kokkos::create_mirror_view(in);
        for (auto b : a.grid.blocks)
            for (int c = 0; c < b.columns(); ++c) {
                auto first = (b.x(c) * a.grid.ny + b.y(c)) * b.nz;
                for (int k = 0; k < b.nz; ++k)
                    host(b.base(c) + k) = x[order.inverse[first + k]];
            }
        Kokkos::deep_copy(in, host);
        row.applied_to.push_back(collect(in));
        Kokkos::fence();
        const auto start = Clock::now();
        a.apply(in, out);
        Kokkos::fence();
        m.apply_s += elapsed(start);
        ++m.applies;
        row.ax_W.push_back(collect(out));
    }

    Solve solve(double scale) {
        Solve s;
        s.power_scale = scale;
        n1::Result native;
        native.reference_K = p.bottom_K;
        auto& a = *level;
        timing.samples.clear();
        Kokkos::fence();
        const auto start = Clock::now();
        d::V x("rise", a.grid.size), b("rhs", a.grid.size), load("load", a.grid.size);
        auto f = source, base = rhs;
        Kokkos::parallel_for(
            "scale load", a.grid.size, KOKKOS_LAMBDA(int i) {
                load(i) = scale * f(i);
                b(i) = scale * base(i);
            });
        s.native_converged = d::pcg(p, options, a, b, x, native, halo, reduction);
        Kokkos::fence();
        m.solve_s += elapsed(start);
        ++m.solves;
        verify_mode();
        record_pc(native);
        auto audit_start = Clock::now();
        s.iterations = native.iterations;
        s.source_W = collect(load);
        s.rhs_W = collect(b);
        s.rise_K = collect(x);
        s.zero_rhs =
            std::ranges::all_of(s.rhs_W, [](double v) { return std::fpclassify(v) == FP_ZERO; });
        if (!s.zero_rhs && s.native_converged)
            s.native_relative = native.true_relative_residual;
        if (!s.native_converged) {
            s.failure = "pcg: breakdown or true residual gate";
        } else {
            // Keep N1's native heat audit in addition to the independent
            // signed package balance and row replay.
            native.source_W.resize(order.forward.size());
            native.rhs.resize(order.forward.size());
            native.rise.resize(order.forward.size());
            a.grid.collect(load, native.source_W, reduction, "source");
            a.grid.collect(b, native.rhs, reduction, "rhs");
            a.grid.collect(x, native.rise, reduction, "rise");
            s.flux_W.assign(6 * order.forward.size(), absent);
            const std::array stride{
                (p.y.size() - 1) * (p.z.size() - 1), p.z.size() - 1, std::size_t{1}};
            auto audit_options = options;
            audit_options.face = [&](const n1::Face& face) {
                auto c = order.inverse.at(face.cell);
                if (face.side)
                    s.flux_W.at(6 * c + face.side - 1) = face.out_W;
                else {
                    auto neighbor = order.inverse.at(face.cell + stride[face.axis]);
                    s.flux_W[6 * c + 2 * face.axis + 1] = face.out_W;
                    s.flux_W[6 * neighbor + 2 * face.axis] = face.neighbor_out_W;
                }
            };
            auto scaled = p;
            scaled.ambient_K = p.bottom_K + scale * (p.ambient_K - p.bottom_K);
            for (auto& src : scaled.sources)
                src.watts *= scale;
            auto result = d::audit(scaled, audit_options, std::move(native), nullptr);
            s.native_audit = bool(result);
            if (result) {
                auto& balance = result.value().balance;
                s.injected_W = balance.injected_W;
                s.external_W = balance.external_W;
                s.max_jump_W = balance.max_jump_W;
            } else
                s.failure = result.error().path + ": " + result.error().reason;
        }
        m.audit_s += elapsed(audit_start);
        return s;
    }
};

std::string hardware() {
    struct utsname os{};
    if (uname(&os) != 0)
        throw std::runtime_error("uname failed");
    std::string line, cpu;
    std::ifstream info("/proc/cpuinfo");
    while (std::getline(info, line))
        if (line.starts_with("model name")) {
            cpu = line.substr(line.find(':') + 1);
            break;
        }
    return std::string(os.sysname) + " " + os.machine + cpu;
}
} // namespace

bool valid(const RunPlanV1& plan) {
    const auto& g = plan.grid;
    const auto& axes = g.axes_m;
    if (plan.method != n1::method || plan.probes.empty() || plan.power_scales.empty() ||
        std::ranges::find(scenarios, plan.scenario) == scenarios.end() ||
        (plan.scenario == "cold" ? plan.power_scales.size() != 1 : plan.power_scales.size() < 2) ||
        !std::ranges::all_of(axes, d::valid_axis) || g.sources.size() > d::max_sources)
        return false;
    auto positive = [](double v) { return v > 0 && std::isfinite(v); };
    if (!positive(g.bottom_K) || !positive(g.h_W_m2K) ||
        !std::is_eq(g.bottom_K <=> g.reference_K) || !positive(g.ambient_K) ||
        (!g.sources.empty() && !std::is_eq(g.bottom_K <=> g.ambient_K)))
        return false;
    auto nx = axes[0].size() - 1, ny = axes[1].size() - 1, nz = axes[2].size() - 1;
    if (!d::dimensions(nx, ny, nz, n1::default_max_cells) || g.k_W_mK.size() != nx * ny * nz)
        return false;
    for (const auto& k : g.k_W_mK)
        if (!std::ranges::all_of(k, positive))
            return false;
    for (const auto& x : plan.probes)
        if (x.size() != g.k_W_mK.size() ||
            !std::ranges::all_of(x, [](double v) { return std::isfinite(v); }))
            return false;
    for (double scale : plan.power_scales)
        if (!std::isfinite(scale) || scale < 0 ||
            !positive(g.bottom_K + scale * (g.ambient_K - g.bottom_K)))
            return false;
    auto p = translate(g, indices(nx, ny, nz));
    if (!d::fits_levels(p, {}))
        return false;
    std::size_t remaining = 25000000;
    double total = 0;
    for (const auto& s : p.sources) {
        if (!std::isfinite(s.watts) || s.watts < 0)
            return false;
        for (int i = 0; i < 3; ++i)
            if (!(s.lo[i] >= axes[i].front() && s.hi[i] <= axes[i].back() && s.lo[i] < s.hi[i]))
                return false;
        d::Patch patch(p, s);
        auto cells = std::size_t(patch.x.end - patch.x.begin) * (patch.y.end - patch.y.begin) *
                     (patch.z.end - patch.z.begin);
        if (cells > remaining || !std::isfinite(patch.density) ||
            (s.watts > 0 && !positive(patch.density)))
            return false;
        remaining -= cells;
        total += s.watts;
    }
    return std::isfinite(total) &&
           std::isfinite(total * *std::ranges::max_element(plan.power_scales));
}

Row execute(const RunPlanV1& plan, std::string_view mode) {
    Row row{};
    row.mode = mode;
    row.method = n1::method;
    row.scenario = plan.scenario;
    auto& m = row.measured;
    m.hardware = hardware();
    m.compiler = __VERSION__;
    m.precision = "binary64";
    m.process = getpid();
    m.solver_revision = core_revision;
    m.setup_s = m.pc_s = m.apply_s = m.solve_s = m.audit_s = 0;
    Kokkos::ScopeGuard scope(Kokkos::InitializationSettings().set_num_threads(2));
    m.threads = Kokkos::DefaultExecutionSpace().concurrency();
    m.backend = std::string(Kokkos::DefaultExecutionSpace::name()) + " Kokkos " +
                std::to_string(KOKKOS_VERSION);
    CoreAdapter backend(m);
    for (double scale : plan.power_scales) {
        if (row.solutions.empty() || plan.scenario == "reassemble")
            backend.prepare(plan.grid, mode);
        row.solutions.push_back(backend.solve(scale));
        if (row.solutions.size() == 1) {
            backend.observe(row);
            for (const auto& x : plan.probes)
                backend.apply(x, row);
        }
        if (!row.solutions.back().failure.empty())
            break;
    }
    Kokkos::fence();
    m.peak_rss_bytes = peak_rss();
    return row;
}
} // namespace chipcae::screen_compare::v1
