#include "concave_test_util.hpp"

using namespace concave_test;

namespace {
void affine(const std::string& mode) {
    auto f = fixture(4);
    geometry_and_spd(f, mode);
    Polynomial u{1, {.3, -.2, .1}, false};
    auto p = manufactured(f, u, mode);
    auto r = solve(f.grid, f.mesh, p);
    heat_balance(r);
    double temperature_error = 0, temperature_scale = 0, flux_error = 0, flux_scale = 0;
    for (std::size_t c = 0; c < r.T_cell.size(); ++c) {
        auto exact = cell_average(f, c, u);
        temperature_error = std::max(temperature_error, std::abs(r.T_cell[c] - exact));
        temperature_scale = std::max(temperature_scale, std::abs(exact));
    }
    for (std::size_t i = 0; i < r.face_flux.size(); ++i) {
        const auto& face = f.grid.faces[i];
        auto exact = flux_integral(f, face, u, p.k[face.lo]);
        const auto area = surface(face_polygon(f, face)).area;
        flux_error = std::max(flux_error, std::abs(r.face_flux[i] - exact) / area);
        flux_scale = std::max(flux_scale, std::abs(exact) / area);
        near(r.T_face[i],
             u.face(face_polygon(f, face)),
             kAffineDoor,
             kZeroTolerance,
             "affine face temperature");
    }
    temperature_error /= temperature_scale;
    flux_error /= flux_scale;
    std::cout << "affine " << mode << " T_relative_Linf=" << temperature_error
              << " flux_density_relative_Linf=" << flux_error << '\n';
    require(at_most(temperature_error, kAffineDoor), "affine T <= 1e-12 (HMM trigger)");
    require(at_most(flux_error, kAffineDoor), "affine flux <= 1e-12 (HMM trigger)");
}

void rates(const std::string& mode) {
    std::vector<Errors> errors;
    for (int n : {4, 8, 16}) {
        auto f = fixture(n);
        geometry_and_spd(f, mode);
        Polynomial u{1, {.3, -.2, .1}, true};
        auto p = manufactured(f, u, mode);
        auto r = solve(f.grid, f.mesh, p);
        heat_balance(r);
        Errors error;
        // Parent spacing halves; every aggregate has at most three parents.
        error.h = 1. / n;
        double total_volume = 0, total_area = 0;
        for (std::size_t c = 0; c < r.T_cell.size(); ++c) {
            double delta = r.T_cell[c] - cell_average(f, c, u);
            error.l2 += f.grid.cv_volume[c] * delta * delta;
            total_volume += f.grid.cv_volume[c];
        }
        for (std::size_t i = 0; i < r.face_flux.size(); ++i) {
            const auto& face = f.grid.faces[i];
            const auto area = surface(face_polygon(f, face)).area;
            double delta = (r.face_flux[i] - flux_integral(f, face, u, p.k[face.lo])) / area;
            error.flux += area * delta * delta;
            total_area += area;
        }
        error.l2 = std::sqrt(error.l2 / total_volume);
        error.flux = std::sqrt(error.flux / total_area);
        std::cout << std::setprecision(15) << "quadratic " << mode << " n=" << n
                  << " T_L2=" << error.l2 << " flux_density_L2=" << error.flux << '\n';
        errors.push_back(error);
    }
    for (std::size_t i = 1; i < errors.size(); ++i) {
        double pt = order(errors[i - 1].l2, errors[i].l2, errors[i - 1].h, errors[i].h);
        double pq = order(errors[i - 1].flux, errors[i].flux, errors[i - 1].h, errors[i].h);
        std::cout << "observed " << mode << " level=" << i << " T_order=" << pt
                  << " flux_order=" << pq << '\n';
        require(at_least(pt + kOrderSlack, kTemperatureOrder), "quadratic temperature order >= .8");
        require(at_least(pq + kOrderSlack, kFluxOrder), "quadratic flux order >= .7");
    }
}
} // namespace

int main(int argc, char** argv) {
    PetscSession petsc(argc, argv);
    Suite suite;
    suite.run("orthogonal global solve agrees with independent harmonic TPFA", [] {
        auto m = cube(2);
        auto g = take(fv::build_grid(m), "TPFA reference grid");
        auto p = problem(g);
        for (std::size_t c = 0; c < g.cv_volume.size(); ++c) {
            p.k[c] = {1 + g.cv_centroid[c][0], 2, 3};
            p.q_vol[c] = 2;
        }
        // Break transverse symmetry: the existing relative face-jump diagnostic
        // needs a nonzero reference flux on each interior face. Exactly zero
        // y flux would compare two roundoff-sized values with each other.
        p.bcs = {dirichlet("face:xmin", 1),
                 dirichlet("face:xmax", 3),
                 dirichlet("face:ymin", 1.5),
                 dirichlet("face:ymax", 2.5),
                 dirichlet("face:zmin", .5)};
        fv::ThermalBc robin{};
        robin.kind = fv::ThermalBc::Kind::Robin;
        robin.target = "face:zmax";
        robin.h = 5;
        robin.T_inf = 2;
        p.bcs.push_back(robin);
        auto reference = tpfa(m, p); // Independently assembled harmonic-resistance stencil.
        auto result = solve(g, m, p);
        heat_balance(result);
        for (std::size_t c = 0; c < reference.size(); ++c)
            near(result.T_cell[c],
                 reference[c],
                 kAffineDoor,
                 kZeroTolerance,
                 "global harmonic TPFA equivalence");
    });
    suite.run("TPFA requires orthogonal geometry and conductivity alignment", [] {
        auto m = cube(1);
        auto g = take(fv::build_grid(m), "regular routing grid");
        auto regular = take(fv::detail::build_local_hybrid(g, 0, {1, 2, 3}), "regular TPFA");
        require(regular.uses_tpfa, "Cartesian orthogonal box selects TPFA");
        // Unit box: each half-cell transmissibility is 2*k_d, from Fourier's law.
        for (std::size_t i = 0; i < regular.b.size(); ++i) {
            const auto& face = g.faces[g.cv_faces[i]];
            near(static_cast<double>(regular.W[i * regular.b.size() + i]),
                 2. * (face.axis + 1),
                 kAffineDoor,
                 kZeroTolerance,
                 "independent TPFA diagonal");
        }
        auto rotated = box_poly({0, 0, 0}, {1, 1, 1});
        const double angle = std::acos(-1.) / 6;
        for (auto& ring : rotated)
            for (auto& x : ring) {
                double a = x[0], b = x[1];
                x[0] = std::cos(angle) * a - std::sin(angle) * b;
                x[1] = std::sin(angle) * a + std::cos(angle) * b;
            }
        auto tilted = hand_grid(m, {rotated});
        require(take(fv::detail::build_local_hybrid(tilted, 0, {1, 1, 1}), "rotated isotropic")
                    .uses_tpfa,
                "isotropic principal directions allow rotated orthogonal boxes");
        require(!take(fv::detail::build_local_hybrid(tilted, 0, {1, 2, 3}), "rotated anisotropic")
                     .uses_tpfa,
                "misaligned anisotropic tensor selects HMM");
        for (auto& ring : rotated)
            for (auto& x : ring)
                x[0] += .2 * x[2];
        auto skew = hand_grid(m, {rotated});
        require(!take(fv::detail::build_local_hybrid(skew, 0, {1, 1, 1}), "skew prism").uses_tpfa,
                "nonorthogonal cell selects HMM");
        auto invalid = g;
        invalid.cv_volume[0] *= 2;
        rejected(fv::detail::build_local_hybrid(invalid, 0, {1, 2, 3}), "hybrid geometry gate");
        rejected(fv::detail::build_local_hybrid(g, 0, {0, 2, 3}), "hybrid nonpositive tensor");
        constexpr double kThinHeight = 2e-10;
        auto thin = take(fv::build_grid(boxes({{0, 1}, {0, 1}, {0, kThinHeight}})), "thin box");
        auto thin_op = take(fv::detail::build_local_hybrid(thin, 0, {1, 1, 1}), "thin TPFA");
        require(thin_op.uses_tpfa, "thin orthogonal box uses exact distances without a floor");
        for (std::size_t i = 0; i < thin_op.b.size(); ++i) {
            const auto& face = thin.faces[thin.cv_faces[i]];
            const auto height = face.axis == 2 ? kThinHeight : 1.;
            near(static_cast<double>(thin_op.W[i * thin_op.b.size() + i]),
                 2 * face.area / height,
                 kZeroTolerance,
                 kAffineDoor,
                 "thin TPFA has unfloored analytic half cell resistance");
        }
    });
    suite.run("missing or invalid thresholds fail closed", [] {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        require(!at_most(0) && !at_most(0, std::nullopt), "omitted error door rejects even zero");
        require(!at_least(2) && !at_least(2, std::nullopt), "omitted rate door rejects good order");
        require(!at_most(nan, kAffineDoor) && !at_most(0, nan) && !at_most(0, -kAffineDoor),
                "invalid errors and doors reject");
        require(!at_least(nan, kTemperatureOrder) && !at_least(2, nan), "invalid rate rejects");
        require(at_most(kAffineDoor, kAffineDoor) && at_least(kTemperatureOrder, kTemperatureOrder),
                "closed doors include their boundary");
        require(!at_most(2 * kAffineDoor, kAffineDoor) && !at_least(0, kTemperatureOrder),
                "configured doors reject bad measurements");
    });
    for (const std::string mode : {"diag", "scalar"}) {
        suite.run("production concave affine " + mode, [&] { affine(mode); });
        suite.run("production concave quadratic rates " + mode, [&] { rates(mode); });
    }
    return suite.finish();
}
