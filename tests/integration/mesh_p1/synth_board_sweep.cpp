#include "support.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <utility>
#include <vector>

namespace {
using namespace chipcae::mesh;
using Clock = std::chrono::steady_clock;
struct LayerSpec {
    double thickness;
    Local n_elem_min;
    double grading = 1;
};
struct BoardSpec {
    std::string name;
    double X, Y;
    std::vector<LayerSpec> layers;
    Local nx, ny;
};

std::vector<BoardSpec> boards() {
    std::vector<BoardSpec> result{
        {"bga4", .01, .01, {{.0001, 1}, {.0004, 2}, {.0004, 2}, {.0001, 1}}, 4, 4},
        {"strip5to1",
         .05,
         .01,
         {{.00005, 1}, {.00005, 1}, {.0002, 2}, {.0002, 2}, {.00005, 1}, {.00005, 1}},
         8,
         2},
        {"span100", .1, .1, {{.0008, 4}, {.0008, 4}, {.0004, 2}}, 4, 4},
        {"layers15", .02, .02, {}, 6, 6},
        {"graded", .01, .01, {{.001, 4, 1.5}, {.001, 4, 1.0 / 1.5}}, 4, 4}};
    for (int i = 1; i <= 15; ++i) {
        const Local n = i % 2 ? 2 : 10;
        result[3].layers.push_back({n * .00001, n});
    }
    return result;
}

StackModel stack(const BoardSpec& b) {
    StackModel s;
    s.id = b.name;
    s.outline.box = {0, 0, b.X, b.Y};
    const std::string materials[]{"organic", "silicon", "copper"};
    for (std::size_t i = 0; i < b.layers.size(); ++i) {
        Layer l;
        l.name = "layer_" + std::to_string(i + 1);
        l.kind = "Explicit";
        l.material = materials[i % 3];
        l.thickness = b.layers[i].thickness;
        l.n_elem_min = b.layers[i].n_elem_min;
        l.grading = b.layers[i].grading;
        s.layers.push_back(l);
    }
    return s;
}

GridOptions options(const BoardSpec& b, Local ranks = 1, Local levels = 0) {
    GridOptions o;
    o.nx = b.nx;
    o.ny = b.ny;
    o.ranks = ranks;
    o.levels = levels;
    o.max_ratio = 2;
    o.cell_budget = 50000;
    return o;
}

// Every assertion uses k1::expect and reports input context and measured values.
struct Context {
    std::string prefix;
    Context(const BoardSpec& b, const GridOptions& o)
        : prefix(b.name + " ranks=" + std::to_string(o.ranks) +
                 " levels=" + std::to_string(o.levels)) {}
    template <class A, class B>
    void check(bool ok, const std::string& assertion, const A& actual, const B& expected) const {
        if (!ok) {
            std::ostringstream msg;
            msg << std::setprecision(17) << prefix << ' ' << assertion << " actual=" << actual
                << " expected=" << expected;
            k1::expect(ok, msg.str().c_str());
        }
    }
    void near(double actual, double expected, double relative, const std::string& assertion) const {
        check(std::abs(actual - expected) <= relative * expected, assertion, actual, expected);
    }
};

HexMeshArrays build(const StackModel& s, const GridOptions& o, const Context& c) {
    auto result = build_tensor_grid(s, o);
    c.check(bool(result), "synth_build", result ? "success" : result.error().path, "success");
    return std::move(result.value());
}

void validate(const BoardSpec& b, const StackModel& s, const HexMeshArrays& m, const Context& c) {
    std::size_t nz = 0;
    double thickness = 0;
    for (const auto& l : b.layers) {
        nz += static_cast<std::size_t>(l.n_elem_min);
        thickness += l.thickness;
    }
    const auto& z = m.axes[2];
    c.check(z.size() == nz + 1, "synth_z_axis size", z.size(), nz + 1);
    c.check(z.front() == 0, "synth_z_axis origin", z.front(), 0);
    for (std::size_t d = 0; d < 3; ++d) {
        const auto& axis = m.axes[d];
        const std::string label = (d == 2 ? "synth_z_axis" : "synth_counts_and_axes") +
                                  std::string(" axis=") + std::to_string(d);
        c.check(axis.size() >= 2, label + " size", axis.size(), ">=2");
        for (std::size_t k = 1; k < axis.size(); ++k)
            c.check(axis[k] > axis[k - 1],
                    label + " cell=" + std::to_string(k - 1),
                    axis[k] - axis[k - 1],
                    ">0");
        if (d < 2) {
            c.check(
                axis.front() == s.outline.box[d], label + " first", axis.front(), s.outline.box[d]);
            c.check(axis.back() == s.outline.box[d + 2],
                    label + " last",
                    axis.back(),
                    s.outline.box[d + 2]);
        }
    }
    std::size_t offset = 0;
    double prefix = 0;
    c.check(z[0] == prefix, "synth_z_axis boundary=0", z[0], prefix);
    for (std::size_t i = 0; i < b.layers.size(); ++i) {
        const auto& l = b.layers[i];
        const auto label = "synth_z_axis layer=" + s.layers[i].name;
        for (Local k = 0; k < l.n_elem_min; ++k) {
            const double dz = l.grading == 1
                                  ? l.thickness / l.n_elem_min
                                  : l.thickness * std::pow(l.grading, k) * (l.grading - 1) /
                                        (std::pow(l.grading, l.n_elem_min) - 1);
            const auto j = offset + static_cast<std::size_t>(k);
            c.near(z[j + 1] - z[j], dz, 1e-12, label + " cell=" + std::to_string(k));
        }
        offset += static_cast<std::size_t>(l.n_elem_min);
        prefix += l.thickness;
        c.near(z[offset], prefix, 1e-14, label + " top boundary");
    }
    const auto columns = (m.axes[0].size() - 1) * (m.axes[1].size() - 1);
    const auto cells = m.attribute.size();
    c.check(cells == columns * nz, "synth_counts_and_axes cells", cells, columns * nz);
    c.check(m.hex.size() == 8 * cells, "synth_counts_and_axes hex", m.hex.size(), 8 * cells);
    c.check(m.vertices.size() % 3 == 0, "synth_volume_total vertices", m.vertices.size() % 3, 0);
    c.check(m.elem_gid.size() == cells, "synth_counts_and_axes gid size", m.elem_gid.size(), cells);
    c.check(m.grid_report.void_cells == 0,
            "synth_counts_and_axes void_cells",
            m.grid_report.void_cells,
            0);
    std::vector<std::size_t> counts(b.layers.size());
    std::vector<double> volumes(b.layers.size());
    double volume = 0;
    for (std::size_t e = 0; e < cells; ++e) {
        const auto label = " cell=" + std::to_string(e);
        c.check(m.elem_gid[e] == static_cast<chipcae::Index>(e),
                "synth_counts_and_axes gid" + label,
                m.elem_gid[e],
                e);
        for (std::size_t corner = 0; corner < 8; ++corner) {
            const auto node = m.hex[8 * e + corner];
            c.check(node >= 0 && static_cast<std::size_t>(node) < m.vertices.size() / 3,
                    "synth_volume_total connectivity" + label + " corner=" + std::to_string(corner),
                    node,
                    m.vertices.size() / 3);
        }
        const auto a = static_cast<std::size_t>(m.hex[8 * e]);
        const auto h = static_cast<std::size_t>(m.hex[8 * e + 6]);
        double v = 1;
        for (std::size_t d = 0; d < 3; ++d) {
            const auto dx = m.vertices[3 * h + d] - m.vertices[3 * a + d];
            c.check(dx > 0, "synth_volume_total" + label + " axis=" + std::to_string(d), dx, ">0");
            v *= dx;
        }
        const auto attr = m.attribute[e];
        c.check(attr > 0 && static_cast<std::size_t>(attr) <= m.attr_table.entries.size(),
                "synth_volume_per_layer attribute" + label,
                attr,
                m.attr_table.entries.size());
        const auto& name = m.attr_table.entries[static_cast<std::size_t>(attr - 1)].layer;
        const auto it = std::find_if(
            s.layers.begin(), s.layers.end(), [&](const Layer& l) { return l.name == name; });
        c.check(it != s.layers.end(),
                "synth_volume_per_layer unknown layer" + label,
                name,
                "input layer name");
        const auto i = static_cast<std::size_t>(it - s.layers.begin());
        ++counts[i];
        volumes[i] += v;
        volume += v;
    }
    c.near(volume, b.X * b.Y * thickness, 1e-12, "synth_volume_total");
    for (std::size_t i = 0; i < b.layers.size(); ++i) {
        const auto label = " layer=" + s.layers[i].name;
        c.check(counts[i] > 0, "synth_volume_per_layer present" + label, counts[i], ">0");
        c.near(
            volumes[i], b.X * b.Y * b.layers[i].thickness, 1e-12, "synth_volume_per_layer" + label);
        c.check(counts[i] == columns * static_cast<std::size_t>(b.layers[i].n_elem_min),
                "synth_counts_and_axes layer count" + label,
                counts[i],
                columns * static_cast<std::size_t>(b.layers[i].n_elem_min));
    }
}

void deterministic(const HexMeshArrays& a, const HexMeshArrays& b, const Context& c) {
    const auto compare = [&](const auto& x, const auto& y, const std::string& field) {
        const auto label = "synth_deterministic " + field;
        c.check(x == y, label, x, y);
    };
    const auto sequence = [&](const auto& x, const auto& y, const std::string& field) {
        c.check(x.size() == y.size(), "synth_deterministic " + field + " size", x.size(), y.size());
        if (x != y) {
            for (std::size_t i = 0; i < x.size(); ++i)
                compare(x[i], y[i], field + " index=" + std::to_string(i));
        }
        c.check(x == y, "synth_deterministic " + field, "different sequences", "equal sequences");
    };
    sequence(a.vertices, b.vertices, "vertices");
    sequence(a.hex, b.hex, "hex");
    sequence(a.attribute, b.attribute, "attribute");
    sequence(a.partitioning, b.partitioning, "partitioning");
    sequence(a.elem_gid, b.elem_gid, "elem_gid");
    compare(a.grid_report.levels, b.grid_report.levels, "levels");
    compare(a.grid_report.rule, b.grid_report.rule, "rule");
    compare(a.grid_report.N_L, b.grid_report.N_L, "N_L");
    sequence(a.grid_report.padding, b.grid_report.padding, "padding");
    sequence(a.grid_report.warnings, b.grid_report.warnings, "warnings");
}
} // namespace

int main() {
#ifdef CHIPCAE_ENABLE_KOKKOS
    Kokkos::ScopeGuard guard;
#endif
    const auto start = Clock::now();
    try {
        std::vector<std::string> measurements;
        const auto table = boards();
        for (const auto& b : table) {
            const auto s = stack(b);
            for (const auto& [ranks, levels] : {std::pair<Local, Local>{1, 0}, {1, 1}, {2, 0}}) {
                const auto o = options(b, ranks, levels);
                const Context c(b, o);
                const auto tick = Clock::now();
                const auto m = build(s, o, c);
                validate(b, s, m, c);
                const auto replay = build(s, o, c);
                validate(b, s, replay, c);
                deterministic(m, replay, c);
                if (ranks == 2) {
                    const auto nz =
                        std::accumulate(b.layers.begin(),
                                        b.layers.end(),
                                        std::size_t{0},
                                        [](std::size_t n, const LayerSpec& l) {
                                            return n + static_cast<std::size_t>(l.n_elem_min);
                                        });
                    c.check(m.partitioning.size() == m.attribute.size(),
                            "synth_partition_columns size",
                            m.partitioning.size(),
                            m.attribute.size());
                    for (std::size_t e = 0; e < m.attribute.size(); ++e) {
                        const auto label = "synth_partition_columns cell=" + std::to_string(e);
                        c.check(m.partitioning[e] >= 0 && m.partitioning[e] < ranks,
                                label + " owner",
                                m.partitioning[e],
                                "[0,2)");
                        c.check(m.partitioning[e] == m.partitioning[(e / nz) * nz],
                                label,
                                m.partitioning[e],
                                m.partitioning[(e / nz) * nz]);
                    }
                }
                std::ostringstream msg;
                msg << c.prefix << " cells=" << m.attribute.size() << " elapsed_ms="
                    << std::chrono::duration<double, std::milli>(Clock::now() - tick).count();
                measurements.push_back(msg.str());
            }
        }
        const BoardSpec ratio{"interface_ratio", .01, .01, {{.0004, 1}, {.00005, 1}}, 4, 4};
        auto o = options(ratio);
        const auto s = stack(ratio);
        const Context rc(ratio, o);
        const auto rejected = build_tensor_grid(s, o);
        rc.check(!rejected, "synth_reject_interface_ratio", bool(rejected), false);
        rc.check(rejected.error().path.find("layers") != std::string::npos,
                 "synth_reject_interface_ratio path",
                 rejected.error().path,
                 "layers");
        o.max_ratio = 10;
        validate(ratio, s, build(s, o, rc), rc);
        o = options(table[2]);
        o.cell_budget = 100;
        const Context bc(table[2], o);
        const auto budget = build_tensor_grid(stack(table[2]), o);
        bc.check(!budget, "synth_reject_budget", bool(budget), false);
        bc.check(budget.error().path.find("cell_budget") != std::string::npos,
                 "synth_reject_budget path",
                 budget.error().path,
                 "cell_budget");
        for (const auto& line : measurements)
            std::cout << line << '\n';
        rusage usage{};
        k1::expect(getrusage(RUSAGE_SELF, &usage) == 0, "synth_measurements getrusage");
#ifdef __APPLE__
        const double rss_mib = static_cast<double>(usage.ru_maxrss) / (1024 * 1024);
#else
        const double rss_mib = static_cast<double>(usage.ru_maxrss) / 1024;
#endif
        std::cout << "total_elapsed_ms="
                  << std::chrono::duration<double, std::milli>(Clock::now() - start).count()
                  << " maxrss_MiB=" << rss_mib << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
