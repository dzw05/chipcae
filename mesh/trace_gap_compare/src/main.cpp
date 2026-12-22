#include "model.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <jsoncons/json.hpp>
#include <stdexcept>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
using namespace gap;
using json = jsoncons::json;

Fixture read_fixture(const char* path) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("cannot open fixture");
    Fixture c{};
    c.raw.assign(std::istreambuf_iterator<char>(input), {});
    const auto obj = json::parse(c.raw);
    c.dbu = obj.at("dbu_m").as<double>();
    c.cu = obj.at("k_cu_W_mK").as<double>();
    c.base = obj.at("k_base_W_mK").as<double>();
    c.cold = obj.at("bottom_K").as<double>();
    c.hot = obj.at("ambient_K").as<double>();
    c.h = obj.at("h_W_m2K").as<double>();
    c.extent = obj.at("extent_dbu").as<Index>();
    c.coarse = obj.at("coarse_pitch_dbu").as<Index>();
    c.extraction = obj.at("extraction_pitch_dbu").as<Index>();
    c.reference = obj.at("reference_pitches_dbu").as<std::array<Index, 3>>();
    c.sections = obj.at("sections_dbu").as<Pair>();
    c.branch = obj.at("branch_y_dbu").as<Pair>();
    const auto normal = obj.at("normal").as<std::string>();
    if (normal != "x" && normal != "z")
        throw std::runtime_error("unsupported fixture normal");
    c.normal = normal == "x" ? 0 : 2;
    for (const auto& l : obj.at("layers").array_range()) {
        c.layers.push_back(
            {l.at("thickness_dbu").as<int>(), l.at("polygons_dbu").as<std::vector<Ring>>()});
    }
    if (c.normal == 0) {
        if (c.layers.size() != 1 || c.layers[0].polygons.empty() || c.layers[0].polygons.size() > 2)
            throw std::runtime_error("expected one layer with one or two rectangular bands");
        std::vector<Pair> bounds;
        for (const auto& ring : c.layers[0].polygons) {
            if (ring.size() != 4)
                throw std::runtime_error("expected rectangular band with four vertices");
            Pair lo = ring.front(), hi = lo;
            for (auto point : ring)
                for (int d = 0; d < 2; ++d) {
                    lo[d] = std::min(lo[d], point[d]);
                    hi[d] = std::max(hi[d], point[d]);
                }
            for (std::size_t i = 0; i < ring.size(); ++i) {
                const auto a = ring[i], b = ring[(i + 1) % ring.size()];
                if ((a[0] != lo[0] && a[0] != hi[0]) || (a[1] != lo[1] && a[1] != hi[1]) ||
                    ((a[0] == b[0]) == (a[1] == b[1])))
                    throw std::runtime_error("expected axis-aligned rectangular band");
            }
            if (lo[0] >= hi[0] || lo[1] >= hi[1])
                throw std::runtime_error("degenerate rectangular band");
            bounds.push_back({lo[0], hi[0]});
        }
        std::sort(bounds.begin(), bounds.end());
        if (bounds.size() == 2) {
            c.gap = {bounds[0][1], bounds[1][0]};
            if (c.gap[0] >= c.gap[1])
                throw std::runtime_error("expected separated rectangular bands");
        }
    } else {
        if (c.layers.size() != 2)
            throw std::runtime_error("expected two diagonal layers");
        std::array<std::array<double, 2>, 2> lines{};
        for (std::size_t layer = 0; layer < 2; ++layer) {
            if (c.layers[layer].polygons.size() != 1)
                throw std::runtime_error("expected one polygon per diagonal layer");
            const auto& ring = c.layers[layer].polygons[0];
            int diagonals = 0;
            for (std::size_t i = 0; i < ring.size(); ++i) {
                const auto a = ring[i], b = ring[(i + 1) % ring.size()];
                if (a == b)
                    throw std::runtime_error("degenerate diagonal polygon edge");
                if (a[0] != b[0] && a[1] != b[1]) {
                    const double slope = double(b[1] - a[1]) / double(b[0] - a[0]);
                    lines[layer] = {slope, a[1] - slope * a[0]};
                    ++diagonals;
                } else if (!((a[0] == b[0] && (a[0] == 0 || a[0] == c.extent[0])) ||
                             (a[1] == b[1] && (a[1] == 0 || a[1] == c.extent[1]))))
                    throw std::runtime_error("diagonal polygon edge must lie on domain boundary");
            }
            if (diagonals != 1)
                throw std::runtime_error("expected exactly one diagonal edge per polygon");
        }
        // The downstream analytic integrator supports the prescribed 3:7 diagonal.
        if (std::abs(lines[0][0] - 3. / 7.) > 1e-10 || std::abs(lines[0][1]) > 1e-10)
            throw std::runtime_error("unsupported fixture diagonal: expected y=3x/7 lower edge");
        const double shift = lines[0][1] - lines[1][1];
        if (std::abs(lines[0][0] - lines[1][0]) > 1e-10 || shift < 0 || shift > c.extent[1] ||
            std::abs(shift - std::round(shift)) > 1e-10)
            throw std::runtime_error("expected parallel diagonals with integral nonnegative shift");
        c.shift = static_cast<int>(std::round(shift));
    }
    return c;
}

json run(const Fixture& c, std::string_view method, std::string_view resolution) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    Diagnostics d;
    const auto field = extract_materials(c, method, resolution, d);
    const auto m = solve_case(c, field, c.normal, false);
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
    struct rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        throw std::runtime_error("getrusage(RUSAGE_SELF) failed");
    double peak_resident = static_cast<double>(usage.ru_maxrss);
#if defined(__APPLE__)
    peak_resident /= 1024.;
#endif
    json row;
    row["peak_virtual_kib"] = json::null();
    row["peak_virtual_status"] = "UNVERIFIED";
#if defined(__linux__)
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.starts_with("VmPeak:")) {
            row["peak_virtual_kib"] = std::stol(line.substr(7));
            row["peak_virtual_status"] = "measured";
        }
    }
#endif
    row["wall_s"] = seconds;
    row["peak_rss_kib"] = peak_resident;
    row["extraction_cells"] = d.extraction_cells;
    row["temperature_cells"] = field.grid.size();
    row["section_low_K"] = m.sections[0];
    row["section_high_K"] = m.sections[1];
    row["drop_K"] = m.sections[1] - m.sections[0];
    row["surface_K"] = m.surface;
    row["bottom_W"] = m.bottom;
    row["top_W"] = m.top;
    row["specimen_K_W"] = (m.surface - c.cold) / m.bottom;
    row["total_K_W"] = (c.hot - c.cold) / m.bottom;
    row["branch_W"] = m.branch;
    row["transverse_W"] = m.transverse;
    row["abs_transverse_W"] = m.absolute;
    row["global_W"] = m.global;
    row["normalized_global"] = std::abs(m.global) / m.bottom;
    row["max_cell_W"] = m.max_cell;
    row["face_mismatch_W"] = m.mismatch;
    row["true_relative_residual"] = m.residual;
    row["iterations"] = m.iterations;
    row["local_solves"] = d.local_solves;
    row["local_max_residual"] = d.local_max_residual;
    row["copper_dbu3"] = d.copper;
    row["staircase_error_dbu3"] = d.staircase;
    row["max_interface_vertical_fraction"] = d.max_vertical;
    row["interface_through_or"] = d.interface_bits;
    const int gap_width = c.gap[1] - c.gap[0];
    row["gap_width_dbu"] = gap_width;
    row["overlap_dbu2"] = c.shift * (c.extent[0] - 7 * c.shift / 6.);
    const bool connected = c.normal == 0 ? gap_width == 0 : c.shift > 0;
    row["path_status"] = d.channel ? (connected ? "connected" : "false_join")
                                   : (connected ? "false_break" : "separated");
    row["gap_status"] = gap_width > 0 ? (d.channel ? "gap_missed" : "gap_resolved") : "n/a";
    row["extraction_gap_status"] = d.extraction_gap;
    row["raw_sha256"] = d.raw_sha256;
    row["signature"] = d.signature;
    row["projection_signature"] = d.projection;
    row["layout_signature"] = d.layout;
    row["material_signature"] = d.material;
    row["direction_count"] = d.direction_count;
    row["direction_warning"] = d.warning;
    return row;
}

void rank_rows() {
    double a, b, c, d, e, f, u, v;
    while (std::cin >> a >> b >> c >> d >> e >> f >> u >> v) {
        auto r = compare_revisions({a, b, c}, {d, e, f}, u, v);
        std::cout << r.reference_order << ' ' << r.method_order << ' ' << r.reversal << ' '
                  << r.conclusion << '\n';
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--rank") {
        rank_rows();
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--fixture-info") {
        const auto c = read_fixture(argv[2]);
        json info;
        info["gap"] = c.gap;
        info["shift"] = c.shift;
        std::cout << info << '\n';
        return 0;
    }
    if (argc != 4)
        throw std::runtime_error("expected validated fixture, method and resolution");
    // exec preserves the launcher's ru_maxrss on Linux. Fork after exec so the
    // measurement starts with this worker's resident pages, before Kokkos or solving.
    const auto child = fork();
    if (child < 0)
        throw std::runtime_error("cannot fork measurement worker");
    if (child > 0) {
        int status = 0;
        if (waitpid(child, &status, 0) < 0 || !WIFEXITED(status))
            throw std::runtime_error("measurement worker did not exit normally");
        return WEXITSTATUS(status);
    }
    Kokkos::ScopeGuard runtime;
    std::cout << run(read_fixture(argv[1]), argv[2], argv[3]) << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
