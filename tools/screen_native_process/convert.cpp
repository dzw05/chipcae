#include "case_v2.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <regex>
#include <stdexcept>

// Candidate, not for merge, UNVERIFIED. File handoff only; no solver linkage.
// Wire format: product.cpp grid/read_dies and native_v2_reader.hpp @ dda19846;
// six-face/source order also documented by tools/native_conv/v2_conversion.py.
int main(int argc, char** argv) try {
    if (argc != 5)
        throw std::invalid_argument("usage: convert input output nx ny (synthetic only)");
    std::ifstream input(argv[1]);
    if (!input)
        throw std::invalid_argument("input unavailable");
    std::string raw((std::istreambuf_iterator<char>(input)), {});
    const auto c = chipcae::screen_compare::v2::parse(raw);
    std::array<std::vector<double>, 3> axes;
    for (std::size_t d = 0; d < 2; ++d) {
        std::string arg(argv[d + 3]);
        if (!std::regex_match(arg, std::regex("[1-9][0-9]{0,3}")))
            throw std::invalid_argument("invalid grid count");
        const auto n = std::stoul(arg);
        // Only generated x/y nodes may move: at most two representable steps
        // from an original physical edge. Never apply a geometry-scale tolerance.
        const auto near = [](double edge, double node) {
            for (int step = 0; step <= 2; ++step) {
                if (edge == node)
                    return true;
                edge = std::nextafter(edge, node);
            }
            return false;
        };
        std::vector<double> edges{c.footprint[d], c.footprint[d + 2]};
        for (const auto& s : c.surface_sources) {
            edges.push_back(s.rect[d]);
            edges.push_back(s.rect[d + 2]);
        }
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
        for (std::size_t j = 1; j < edges.size(); ++j)
            if (near(edges[j - 1], edges[j]))
                throw std::invalid_argument(
                    "distinct physical edges within 2 ulp (ambiguous chain)");
        axes[d] = edges;
        std::vector<double> snapped;
        for (std::size_t i = 0; i <= n; ++i) {
            const double node = i == n ? c.footprint[d + 2]
                                       : c.footprint[d] + (c.footprint[d + 2] - c.footprint[d]) *
                                                              double(i) / double(n);
            std::vector<double> matches;
            for (double edge : edges)
                if (near(edge, node))
                    matches.push_back(edge);
            if (matches.size() > 1)
                throw std::invalid_argument("uniform node within 2 ulp of multiple physical edges");
            if (matches.empty()) {
                axes[d].push_back(node);
            } else if (node != matches.front()) {
                if (std::find(snapped.begin(), snapped.end(), matches.front()) != snapped.end())
                    throw std::invalid_argument("chain of uniform nodes snapping to physical edge");
                snapped.push_back(matches.front());
            }
        }
        std::sort(axes[d].begin(), axes[d].end());
        axes[d].erase(std::unique(axes[d].begin(), axes[d].end()), axes[d].end());
    }
    axes[2] = c.z;
    const std::array<std::size_t, 3> n = {
        axes[0].size() - 1, axes[1].size() - 1, axes[2].size() - 1};
    if (n[0] > 1000000 / n[1] || n[0] * n[1] > 1000000 / n[2])
        throw std::invalid_argument("candidate exceeds product one million cell limit");
    const auto cells = n[0] * n[1] * n[2];
    struct Die {
        std::array<std::size_t, 3> lo, hi;
        bool bottom;
    };
    std::vector<Die> dies;
    auto index = [&](std::size_t d, double x) {
        return std::size_t(std::lower_bound(axes[d].begin(), axes[d].end(), x) - axes[d].begin());
    };
    for (const auto& s : c.surface_sources) {
        if (!std::regex_match(s.id, std::regex("[A-Za-z0-9_.-]{1,96}")) || s.power_W <= 0)
            throw std::invalid_argument("native surface id/power unsupported");
        auto z = index(2, s.z);
        Die die{{index(0, s.rect[0]), index(1, s.rect[1]), z ? z - 1 : 0},
                {index(0, s.rect[2]), index(1, s.rect[3]), z ? z : 1},
                z == 0};
        for (const auto& other : dies)
            if (die.lo[0] < other.hi[0] && other.lo[0] < die.hi[0] && die.lo[1] < other.hi[1] &&
                other.lo[1] < die.hi[1] && die.lo[2] < other.hi[2] && other.lo[2] < die.hi[2])
                throw std::invalid_argument("native reporting dies overlap");
        dies.push_back(die);
    }
    if (dies.empty())
        throw std::invalid_argument("candidate requires a surface source/reporting die");
    std::ofstream out(argv[2]);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << std::setprecision(17) << "chipcae.native-input/2\n";
    for (auto v : n)
        out << v << ' ';
    out << '\n';
    for (const auto& a : axes) {
        for (double v : a)
            out << v << ' ';
        out << '\n';
    }
    out << "scalar " << c.materials.size() << '\n';
    for (const auto& m : c.materials)
        out << m.conductivity << ' ' << m.conductivity << ' ' << m.conductivity << '\n';
    for (std::size_t x = 0; x < n[0]; ++x)
        for (std::size_t y = 0; y < n[1]; ++y)
            for (std::size_t z = 0; z < n[2]; ++z) {
                const auto l = std::find_if(c.layers.begin(), c.layers.end(), [&](const auto& v) {
                    return v.zmin <= c.z[z] && c.z[z + 1] <= v.zmax;
                });
                const auto m = std::find_if(c.materials.begin(),
                                            c.materials.end(),
                                            [&](const auto& v) { return v.id == l->material_id; });
                out << std::distance(c.materials.begin(), m) << ' ';
            }
    out << "\n0\n";
    for (std::size_t i = 0; i < cells; ++i)
        out << "0 ";
    out << "\nexplicit6\n";
    const std::array<const char*, 6> faces = {"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"};
    using B = chipcae::screen_compare::v2::Boundary;
    for (std::size_t i = 0; i < 6; ++i) {
        const auto& b = c.boundaries[i];
        out << faces[i] << ' ';
        if (b.kind == B::Kind::adiabatic)
            out << "adiabatic";
        else {
            out << (b.kind == B::Kind::temperature ? "fixed " : "convective ") << b.temperature_K;
            if (b.kind == B::Kind::convection)
                out << ' ' << b.h_W_m2K;
        }
        out << '\n';
    }
    out << "0\n" << dies.size() << '\n';
    for (std::size_t i = 0; i < dies.size(); ++i) {
        const auto& s = c.surface_sources[i];
        out << s.id << " D" << i << (dies[i].bottom ? " zmin " : " zmax ") << s.rect[0] << ' '
            << s.rect[1] << ' ' << s.z << ' ' << s.rect[2] << ' ' << s.rect[3] << ' ' << s.z << ' '
            << s.power_W << '\n';
    }
    out << dies.size() << '\n';
    for (std::size_t i = 0; i < dies.size(); ++i) {
        out << 'D' << i << ' ';
        for (auto v : dies[i].lo)
            out << v << ' ';
        for (auto v : dies[i].hi)
            out << v << ' ';
        const auto& p = dies[i].lo;
        out << (p[0] * n[1] + p[1]) * n[2] + p[2] << '\n';
    }
    out.close();
    std::cout << "cells=" << cells << " UNVERIFIED\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}
