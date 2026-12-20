#include "model.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <jsoncons/json.hpp>
#include <stdexcept>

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
    c.normal = obj.at("normal").as<std::string>() == "x" ? 0 : 2;
    for (const auto& l : obj.at("layers").array_range()) {
        c.layers.push_back(
            {l.at("thickness_dbu").as<int>(), l.at("polygons_dbu").as<std::vector<Ring>>()});
    }
    const auto& rings = c.layers.at(0).polygons;
    if (c.normal == 0 && rings.size() == 2)
        c.gap = {rings[0].at(1)[0], rings[1].at(0)[0]};
    if (c.normal == 2) {
        for (auto [x, y] : c.layers.at(1).polygons.at(0))
            c.shift = std::max(c.shift, 3 * x / 7 - y);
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
    // ru_maxrss can include the Python launcher's peak before exec. Read the
    // high-water marks for this worker's own address space after the solve.
    std::ifstream status("/proc/self/status");
    std::string key;
    long peak_virtual = 0, peak_resident = 0;
    while (status >> key) {
        if (key == "VmPeak:")
            status >> peak_virtual;
        if (key == "VmHWM:")
            status >> peak_resident;
        std::getline(status, key);
    }
    if (peak_resident <= 0 || peak_resident > peak_virtual)
        throw std::runtime_error("invalid worker peaks from Linux /proc/self/status");
    json row;
    row["peak_virtual_kib"] = peak_virtual;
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
    if (argc != 4)
        throw std::runtime_error("expected validated fixture, method and resolution");
    Kokkos::ScopeGuard runtime;
    std::cout << run(read_fixture(argv[1]), argv[2], argv[3]) << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
