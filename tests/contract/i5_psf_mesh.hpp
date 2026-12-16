#pragma once

#include "chipcae/core/communicator.hpp"
#include "chipcae/mesh/cut/plane_cut.hpp"

#ifdef CHIPCAE_ENABLE_MPI
#include <mpi.h>
#endif

#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace i5_psf {
using chipcae::Index;
using chipcae::Real;
using chipcae::mesh::Expected;
using chipcae::mesh::HexMeshArrays;
using chipcae::mesh::Local;
using chipcae::mesh::cut::CutLayerArrays;
using Vector = std::array<Real, 3>;

inline void check(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class T>
T value(Expected<T> result) {
    if (!result)
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    return std::move(result.value());
}

inline bool same_bits(Real a, Real b) {
    return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

// Initialize even for a singleton: the VTKHDF writer calls MPI collectives.
struct MpiGuard {
    MpiGuard(int& argc, char**& argv) {
#ifdef CHIPCAE_ENABLE_MPI
        MPI_Init(&argc, &argv);
#else
        (void)argc;
        (void)argv;
#endif
    }
    ~MpiGuard() {
#ifdef CHIPCAE_ENABLE_MPI
        MPI_Finalize();
#endif
    }
};

struct Runtime {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    chipcae::Communicator comm = chipcae::Communicator::world();
    ~Runtime() {
        if (comm.rank() == 0)
            std::cout
                << "measured runtime_seconds="
                << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                << " np=" << comm.size() << '\n';
    }
};

inline void psf_shape(const CutLayerArrays& cut, std::size_t count) {
    check(cut.psf_elem_gid[0].size() == count && cut.psf_elem_gid[1].size() == count &&
              cut.psf_side.size() == count && cut.psf_area.size() == count &&
              cut.psf_centroid.size() == count,
          "R2(a): psf array lengths, expected " + std::to_string(count) +
              ", got area=" + std::to_string(cut.psf_area.size()));
}

inline void ordered(const CutLayerArrays& cut) {
    for (std::size_t i = 1; i < cut.psf_side.size(); ++i)
        check(std::pair{cut.psf_elem_gid[0][i - 1], cut.psf_side[i - 1]} <
                  std::pair{cut.psf_elem_gid[0][i], cut.psf_side[i]},
              "P4: (gid0, side) keys must be strictly increasing, without sorting");
}

inline void clear_psf(CutLayerArrays& cut) {
    for (auto& gids : cut.psf_elem_gid)
        gids.clear();
    cut.psf_side.clear();
    cut.psf_area.clear();
    cut.psf_centroid.clear();
}

struct Synthetic {
    HexMeshArrays mesh;
    CutLayerArrays cut;
};

inline Synthetic synthetic() {
    HexMeshArrays mesh;
    mesh.attr_table.entries = {{"center", "", 1, 1}, {"neighbors", "", 1, 2}};
    mesh.attr_table.bodies = {{"center", 1}, {"neighbors", 2}};
    std::map<Vector, Local> vertices;
    const auto add_cell = [&](Vector lo, Vector hi, Local attribute, Index gid) {
        constexpr int corner[8][3] = {
            {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
        for (const auto& c : corner) {
            Vector p{};
            for (int d = 0; d < 3; ++d)
                p[d] = c[d] ? hi[d] : lo[d];
            const auto [it, inserted] = vertices.emplace(p, static_cast<Local>(vertices.size()));
            if (inserted) {
                mesh.vertices.insert(mesh.vertices.end(), p.begin(), p.end());
                mesh.node_gid.push_back(it->second);
                mesh.node_layer.push_back(0);
                mesh.node_column.push_back(0);
            }
            mesh.hex.push_back(it->second);
        }
        mesh.attribute.push_back(attribute);
        mesh.elem_gid.push_back(gid);
        mesh.partitioning.push_back(0);
    };
    add_cell({0, 0, 0}, {2, 2, 2}, 1, 100);
    for (Local side = 0; side < 6; ++side) {
        Vector lo{0, 0, 0}, hi{2, 2, 2};
        const auto axis = side / 2;
        lo[axis] = side % 2 ? 2 : -2;
        hi[axis] = side % 2 ? 4 : 0;
        add_cell(lo, hi, 2, 200 + side);
    }
    for (auto& axis : mesh.axes)
        axis = {-2, -1, 0, 1, 2, 3, 4};
    chipcae::mesh::cut::CutGeometry geometry;
    geometry.planes.push_back({1, {1, 1, 1}, 3});
    // Mutable finalization generates psf. Export polyhedra to exercise the
    // optional non-psf payload as well as the ordinary quadrature arrays.
    chipcae::mesh::cut::CutOptions options;
    options.export_polyhedra = true;
    auto cut = value(build_cut_layer(mesh, geometry, options));
    check(mesh.attribute.size() == 7 &&
              mesh.elem_gid == std::vector<Index>{100, 200, 201, 202, 203, 204, 205},
          "R1: seven retained cells with unchanged global gids");
    check(cut.void_elem.empty(), "R1: no void cells");
    check(cut.cut_elem_gid == std::vector<Index>{100}, "R1: only gid 100 is cut");
    psf_shape(cut, 6);
    ordered(cut);
    for (Local side = 0; side < 6; ++side) {
        check(cut.psf_elem_gid[0][side] == 100 && cut.psf_elem_gid[1][side] == 200 + side &&
                  cut.psf_side[side] == side,
              "R1: expected global tuple (100, 200+s, s), side=" + std::to_string(side));
        // Minimum face: [0,2]^2 minus a unit right triangle. Maximum: that triangle.
        const Real expected = side % 2 ? .5 : 3.5;
        check(std::abs(cut.psf_area[side] - expected) <= 1e-12 * expected,
              "R1: analytic global area, relative tolerance 1e-12, side=" + std::to_string(side));
    }
    return {std::move(mesh), std::move(cut)};
}
} // namespace i5_psf
