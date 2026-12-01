#pragma once

#include "fvm_test_util.hpp"
#include "hybrid_local.hpp"

#include <optional>

namespace concave_test {
using namespace fvm_test;

// Acceptance doors fixed before measurements. The slack is part of the stated
// minimum order, not a tolerance to be increased after observing a failure.
constexpr double kAffineDoor = 1e-12;
constexpr double kGeometryDoor = 1e-10;
constexpr double kMomentDoor = 1e-12;
constexpr double kTemperatureOrder = .8;
constexpr double kFluxOrder = .7;
constexpr double kOrderSlack = 1e-12;
constexpr double kSolverRtol = 1e-14;
constexpr double kTransferDoor = 1e-12;
constexpr double kEnergyDoor = 1e-12;
constexpr double kCellBalanceDoor = 1e-12;
constexpr double kFaceJumpDoor = 1e-9;
constexpr double kHeatBalanceDoor = 1e-9;
constexpr double kZeroTolerance = 0;
constexpr double kPositiveLowerBound = 0;
constexpr double kConcavityWitnessFraction = .125;

inline bool at_most(double value, std::optional<double> threshold = std::nullopt) {
    return threshold && std::isfinite(*threshold) && *threshold >= 0 && std::isfinite(value) &&
           value >= 0 && value <= *threshold;
}
inline bool at_least(double value, std::optional<double> threshold = std::nullopt) {
    return threshold && std::isfinite(*threshold) && *threshold >= 0 && std::isfinite(value) &&
           value >= *threshold;
}

inline void heat_balance(const fv::ThermalResult& r) {
    require(at_most(r.cell_balance_max, kCellBalanceDoor), "hybrid cell heat balance");
    require(at_most(r.face_jump_max, kFaceJumpDoor), "hybrid single valued face flux");
    require(at_most(r.imbalance, kHeatBalanceDoor), "hybrid global heat balance");
}

struct Fixture {
    mesh::HexMeshArrays mesh;
    mesh::cut::CutLayerArrays cut;
    mesh::cut::CutGeometry geometry;
    fv::FvGrid grid;
    std::vector<Poly> pieces; // Independent clipping of each ORIGINAL parent.
};

inline Fixture fixture(int n, bool slab = false) {
    Fixture f;
    f.mesh = cube(n);
    f.geometry.planes =
        slab ? std::vector<mesh::cut::Plane>{{0, {0, 0, 1}, .91}} : oblique().planes;
    // Synthetic material IDs restrict the production merge to a 2x2x1 tile.
    // Three members share a material, and the fourth is a separate material.
    // Conductivity remains identical: these are transparent thermal interfaces.
    f.mesh.attr_table.entries.clear();
    for (int tile = 0; tile < n * n * n / 4; ++tile)
        for (int part = 0; part < 2; ++part)
            f.mesh.attr_table.entries.push_back({"solid", "", 2 * tile + part + 1, 1});
    std::vector<bool> arm(f.mesh.attribute.size());
    for (std::size_t e = 0; e < f.mesh.attribute.size(); ++e) {
        auto lo = vertex(f.mesh, e, 0);
        int i = static_cast<int>(std::lround(n * lo[0]));
        int j = static_cast<int>(std::lround(n * lo[1]));
        int k = static_cast<int>(std::lround(n * lo[2]));
        int tile = ((i / 2) + (n / 2) * (j / 2)) * n + k;
        int part = (i % 2) * (j % 2);
        f.mesh.attribute[e] = 2 * tile + part + 1;
        arm[e] = (i % 2 + j % 2 == 1);
        f.pieces.push_back(element_poly(f.mesh, e, f.geometry));
    }
    mesh::cut::CutOptions options;
    options.quad_degree = 2;
    options.small_sub_vf = 0;
    f.cut = take(mesh::cut::build_cut_layer(std::as_const(f.mesh), f.geometry, options),
                 "production plane cut");
    std::set<std::size_t> recorded;
    for (auto e : f.cut.cut_elem)
        recorded.insert(static_cast<std::size_t>(e));
    for (auto e : f.cut.void_elem)
        recorded.insert(static_cast<std::size_t>(e));
    // Full arm cells use the same public cut-array format. No hand_grid and no
    // merge topology is supplied to the solver: build_grid chooses every union.
    for (std::size_t e = 0; e < arm.size(); ++e)
        if (arm[e] && !recorded.contains(e))
            append_sub_box(f.cut, f.mesh, e, vertex(f.mesh, e, 0), vertex(f.mesh, e, 6));
    for (std::size_t r = 0; r < f.cut.cut_elem.size(); ++r) {
        auto e = static_cast<std::size_t>(f.cut.cut_elem[r]);
        if (arm[e])
            f.cut.small_subs.push_back(f.cut.sub_off[r]);
    }
    f.grid = take(fv::build_grid(f.mesh, &f.cut), "production cut+merge grid");
    return f;
}

inline double cell_average(const Fixture& f, std::size_t c, const Polynomial& u) {
    long double integral = 0, measure = 0;
    const auto& g = f.grid;
    for (auto j = g.constituent_off[c]; j < g.constituent_off[c + 1]; ++j) {
        const auto& poly = f.pieces.at(static_cast<std::size_t>(g.constituent_elem[j]));
        auto v = volume(poly);
        integral += v.volume * u.cell(poly);
        measure += v.volume;
    }
    require(measure > kPositiveLowerBound, "independent union has positive measure");
    return static_cast<double>(integral / measure);
}

inline const Ring& face_polygon(const Fixture& f, const fv::FvFace& face) {
    return matching_face(f.pieces.at(static_cast<std::size_t>(face.parent_elem)), face);
}

inline double flux_integral(const Fixture& f, const fv::FvFace& face, Polynomial u, Vec k) {
    auto s = surface(face_polygon(f, face));
    auto gradient = u.gradient(s.centroid());
    for (int d = 0; d < 3; ++d)
        gradient[d] *= k[d];
    // Each retained face piece still belongs to its original parent, which
    // supplies the outward normal independently of the solver's area vector.
    const auto& g = f.grid;
    bool parent_in_lo = false;
    for (auto j = g.constituent_off[face.lo]; j < g.constituent_off[face.lo + 1]; ++j)
        parent_in_lo |= g.constituent_elem[j] == face.parent_elem;
    require(parent_in_lo, "face piece parent belongs to lo aggregate");
    for (int d = 0; d < 3; ++d)
        near(face.area_vector[d],
             s.area_vector[d],
             kMomentDoor * s.area,
             kZeroTolerance,
             "physical face area vector from independent polygon");
    return -dot(gradient, s.area_vector);
}

inline void geometry_and_spd(const Fixture& f, const std::string& mode) {
    const auto& g = f.grid;
    std::size_t concave = 0, cut_concave = 0;
    std::vector<int> visits(f.pieces.size());
    long double grid_volume = 0, reference_volume = 0;
    for (std::size_t c = 0; c < g.cv_volume.size(); ++c) {
        double defect = take(fv::detail::geometry_defect(g, c), "geometry defect every CV");
        require(at_most(defect, kGeometryDoor), "geometry defect door");
        auto local = take(fv::detail::build_local_mfd(g, c, {1, 2, 3}, mode), "local SPD every CV");
        require(std::isfinite(local.condition) && local.condition >= 1, "finite SPD condition");
        const auto nf = local.b.size();
        for (std::size_t i = 0; i < nf; ++i)
            require(std::isfinite(local.L[i * nf + i]) && local.L[i * nf + i] > kPositiveLowerBound,
                    "positive Cholesky pivot every CV");
        auto hybrid = take(fv::detail::build_local_hybrid(g, c, {1, 2, 3}), "hybrid SPD every CV");
        for (std::size_t i = 0; i < nf; ++i) {
            require(std::isfinite(hybrid.L[i * nf + i]) &&
                        hybrid.L[i * nf + i] > kPositiveLowerBound,
                    "positive hybrid Cholesky pivot every CV");
            const auto& face = g.faces[g.cv_faces[g.cv_face_off[c] + static_cast<std::int64_t>(i)]];
            for (int d = 0; d < 3; ++d) {
                long double wr = 0;
                for (std::size_t j = 0; j < nf; ++j) {
                    const auto& other =
                        g.faces[g.cv_faces[g.cv_face_off[c] + static_cast<std::int64_t>(j)]];
                    wr += hybrid.W[i * nf + j] * (other.centroid[d] - g.cv_centroid[c][d]);
                }
                near(static_cast<double>(wr),
                     (face.lo == static_cast<std::int64_t>(c) ? 1 : -1) * face.area_vector[d] *
                         (d + 1),
                     kAffineDoor * face.area * (d + 1),
                     kZeroTolerance,
                     "hybrid W R = N K");
            }
        }
        long double v = 0;
        Vec first{};
        bool clipped = false;
        Vec lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
        for (auto j = g.constituent_off[c]; j < g.constituent_off[c + 1]; ++j) {
            auto e = static_cast<std::size_t>(g.constituent_elem[j]);
            ++visits.at(e);
            auto moment = volume(f.pieces[e]);
            v += moment.volume;
            first = add(first, moment.first);
            auto parent = volume(element_poly(f.mesh, e));
            clipped |= moment.volume < (1 - kMomentDoor) * parent.volume;
            for (const auto& ring : f.pieces[e])
                for (auto x : ring)
                    for (int d = 0; d < 3; ++d) {
                        lo[d] = std::min(lo[d], x[d]);
                        hi[d] = std::max(hi[d], x[d]);
                    }
        }
        near(g.cv_volume[c], static_cast<double>(v), kZeroTolerance, kMomentDoor, "union volume");
        grid_volume += g.cv_volume[c];
        for (int d = 0; d < 3; ++d)
            near(g.cv_centroid[c][d],
                 first[d] / static_cast<double>(v),
                 kMomentDoor,
                 kZeroTolerance,
                 "union first moment");
        // Three rectangular parents in one 2x2 tile are an L before clipping.
        // Witness nonconvexity after clipping with two points in opposite arms
        // whose midpoint lies strictly in the missing fourth quadrant.
        if (g.constituent_off[c + 1] - g.constituent_off[c] == 3) {
            const double h = f.mesh.axes[0][1] - f.mesh.axes[0][0];
            Vec notch{lo[0] + h, lo[1] + h, .5 * (lo[2] + hi[2])};
            const double delta = kConcavityWitnessFraction * h;
            Vec a = add(notch, {delta, -.5 * delta, 0});
            Vec b = add(notch, {-.5 * delta, delta, 0});
            auto inside_cut = [&](Vec x) {
                return std::all_of(f.geometry.planes.begin(),
                                   f.geometry.planes.end(),
                                   [&](auto plane) { return dot(plane.n, x) <= plane.d; });
            };
            if (inside_cut(a) && inside_cut(b)) {
                ++concave;
                cut_concave += clipped ? 1 : 0;
            }
            if (!clipped) {
                auto h = sub(hi, lo);
                near(g.cv_volume[c] / (h[0] * h[1] * h[2]),
                     .75,
                     kMomentDoor,
                     kZeroTolerance,
                     "L occupies three quarters of its bounding box");
            }
        }
    }
    for (std::size_t e = 0; e < f.pieces.size(); ++e) {
        auto v = volume(f.pieces[e]).volume;
        require(visits[e] == (v > kPositiveLowerBound ? 1 : 0),
                "each retained parent occurs exactly once, and void parents never occur");
        reference_volume += v;
    }
    near(static_cast<double>(grid_volume),
         static_cast<double>(reference_volume),
         kZeroTolerance,
         kMomentDoor,
         "global cut volume closed");
    require(concave > 1 && cut_concave > 0, "many concave aggregates, including physical cuts");
    require(std::any_of(g.faces.begin(), g.faces.end(), [](auto face) { return face.hi >= 0; }),
            "connected multicell solve");
    std::cout << "CVs=" << g.cv_volume.size() << " concave=" << concave
              << " cut_concave=" << cut_concave << " geometry=" << g.max_identity_defect << '\n';
}

inline fv::ThermalProblem manufactured(const Fixture& f, Polynomial u, const std::string& mode) {
    auto p = problem(f.grid);
    p.stabilization = mode;
    p.rtol = kSolverRtol;
    if (u.quadratic)
        std::fill(p.q_vol.begin(), p.q_vol.end(), -12); // -div(diag(1,2,3) grad |x|^2).
    for (std::size_t i = 0; i < f.grid.faces.size(); ++i) {
        const auto& face = f.grid.faces[i];
        if (face.hi >= 0)
            continue;
        auto bc = dirichlet(target(face), u.face(face_polygon(f, face)));
        bc.face = i;
        if (face.side == 6) {
            bc.kind = fv::ThermalBc::Kind::Robin;
            bc.h = 5;
            const auto s = surface(face_polygon(f, face));
            bc.T_inf = bc.T - flux_integral(f, face, u, p.k[face.lo]) / (bc.h * s.area);
        }
        p.bcs.push_back(bc);
    }
    return p;
}
} // namespace concave_test
