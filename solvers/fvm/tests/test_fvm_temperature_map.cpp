#include "chipcae/solvers/fvm/temperature_map.hpp"
#include "concave_test_util.hpp"

using namespace concave_test;

namespace {
struct TransferFixture {
    Fixture source = fixture(4, true);
    std::vector<double> capacity;
    std::vector<fv::TemperaturePoint> points;
    TransferFixture() {
        const auto& g = source.grid;
        constexpr std::array<double, 3> nodes{0, .5, 1};
        constexpr std::array<double, 3> weights{1. / 6, 4. / 6, 1. / 6};
        // Tensor Simpson / Q2 nodal integration is exact through degree three.
        // Sum the rectangular constituents of each concave prism, retaining
        // duplicate geometric nodes with their own explicitly lumped capacity.
        for (std::size_t c = 0; c < g.cv_volume.size(); ++c) {
            double rho_cp = 2 + g.cv_centroid[c][0] + 3 * g.cv_centroid[c][1];
            capacity.push_back(rho_cp);
            for (auto j = g.constituent_off[c]; j < g.constituent_off[c + 1]; ++j) {
                auto e = static_cast<std::size_t>(g.constituent_elem[j]);
                auto lo = vertex(source.mesh, e, 0), hi = vertex(source.mesh, e, 6);
                hi[2] = std::min(hi[2], .91);
                auto h = sub(hi, lo);
                for (std::size_t ix = 0; ix < nodes.size(); ++ix)
                    for (std::size_t iy = 0; iy < nodes.size(); ++iy)
                        for (std::size_t iz = 0; iz < nodes.size(); ++iz)
                            points.push_back({c,
                                              {lo[0] + h[0] * nodes[ix],
                                               lo[1] + h[1] * nodes[iy],
                                               lo[2] + h[2] * nodes[iz]},
                                              rho_cp * h[0] * h[1] * h[2] * weights[ix] *
                                                  weights[iy] * weights[iz]});
            }
        }
        std::reverse(points.begin(), points.end()); // Output must preserve caller order.
    }
};

std::pair<std::vector<double>, std::vector<double>> field(const Fixture& f, Polynomial u) {
    std::vector<double> cells, faces;
    for (std::size_t c = 0; c < f.grid.cv_volume.size(); ++c)
        cells.push_back(cell_average(f, c, u));
    for (const auto& face : f.grid.faces)
        faces.push_back(u.face(face_polygon(f, face)));
    return {cells, faces};
}

void conserved(const TransferFixture& f,
               const std::vector<double>& cells,
               const std::vector<double>& mapped) {
    require(mapped.size() == f.points.size(), "one mapped temperature per requested point");
    const auto& g = f.source.grid;
    std::vector<long double> energy(cells.size()), measure(cells.size());
    long double source = 0, target = 0, total_capacity = 0;
    for (std::size_t p = 0; p < mapped.size(); ++p) {
        require(std::isfinite(mapped[p]), "finite transferred temperature");
        energy[f.points[p].cv] += f.points[p].capacity_weight * mapped[p];
        measure[f.points[p].cv] += f.points[p].capacity_weight;
    }
    for (std::size_t c = 0; c < cells.size(); ++c) {
        double capacity = f.capacity[c] * g.cv_volume[c];
        near(static_cast<double>(measure[c]),
             capacity,
             kZeroTolerance,
             kMomentDoor,
             "test quadrature capacity matches analytic volume");
        near(static_cast<double>(energy[c]),
             capacity * cells[c],
             kZeroTolerance,
             kEnergyDoor,
             "heat capacity weighted cell energy conserved");
        source += capacity * cells[c];
        target += energy[c];
        total_capacity += capacity;
    }
    near(static_cast<double>(target / total_capacity),
         static_cast<double>(source / total_capacity),
         kZeroTolerance,
         kEnergyDoor,
         "global heat capacity weighted mean conserved");
    std::cout << "transfer relative energy error="
              << static_cast<double>(std::abs(target - source) / std::abs(source)) << '\n';
}

void exact(bool affine, bool solved) {
    TransferFixture f;
    geometry_and_spd(f.source, "diag");
    Polynomial u{7, affine ? Vec{.3, -.2, .1} : Vec{}, false};
    auto [cells, faces] = field(f.source, u);
    if (solved) {
        auto p = manufactured(f.source, u, "diag");
        auto r = solve(f.source.grid, f.source.mesh, p);
        cells = r.T_cell;
        faces = r.T_face;
    }
    auto mapped = take(fv::map_temperature(f.source.grid, cells, faces, f.capacity, f.points),
                       "conservative map to concave-prism / Q2 nodes");
    for (std::size_t p = 0; p < mapped.size(); ++p) {
        double reference = u.offset + dot(u.linear, f.points[p].position);
        near(
            mapped[p], reference, kZeroTolerance, kTransferDoor, "constant/affine point exactness");
    }
    conserved(f, cells, mapped);
}
} // namespace

int main(int argc, char** argv) {
    PetscSession petsc(argc, argv);
    Suite suite;
    for (bool affine : {false, true})
        for (bool solved : {false, true})
            suite.run(std::string(affine ? "affine" : "constant") +
                          (solved ? " solved FV to Q2/prism" : " analytic FV to Q2/prism"),
                      [&] { exact(affine, solved); });
    suite.run("non-affine data conserve each CV capacity weighted mean", [] {
        TransferFixture f;
        auto [cells, faces] = field(f.source, {2, {.3, -.2, .1}, true});
        auto mapped = take(fv::map_temperature(f.source.grid, cells, faces, f.capacity, f.points),
                           "non-affine conservative map");
        conserved(f, cells, mapped);
        // Nonzero slopes are retained; a piecewise constant transfer would
        // conserve energy but fail the affine tests above.
    });
    suite.run("transfer rejects incomplete or inconsistent measures", [] {
        TransferFixture f;
        auto [cells, faces] = field(f.source, {7, {.3, -.2, .1}, false});
        auto reject = [&](const auto& cc, const auto& ff, const auto& cp, const auto& points) {
            rejected(fv::map_temperature(f.source.grid, cc, ff, cp, points), "invalid transfer");
        };
        auto short_cells = cells;
        short_cells.pop_back();
        reject(short_cells, faces, f.capacity, f.points);
        auto short_faces = faces;
        short_faces.pop_back();
        reject(cells, short_faces, f.capacity, f.points);
        auto bad_capacity = f.capacity;
        bad_capacity[0] = 0;
        reject(cells, faces, bad_capacity, f.points);
        bad_capacity = f.capacity;
        bad_capacity.pop_back();
        reject(cells, faces, bad_capacity, f.points);
        auto bad_points = f.points;
        bad_points[0].capacity_weight *= 2;
        reject(cells, faces, f.capacity, bad_points);
        bad_points = f.points;
        // Capacity sum alone is insufficient: wrong first moments would make
        // affine exactness and conservation mutually incompatible.
        bad_points[0].position[0] += 1;
        reject(cells, faces, f.capacity, bad_points);
        bad_points = f.points;
        bad_points.erase(
            std::remove_if(bad_points.begin(), bad_points.end(), [](auto p) { return p.cv == 0; }),
            bad_points.end());
        reject(cells, faces, f.capacity, bad_points);
        bad_points = f.points;
        bad_points[0].cv = cells.size();
        reject(cells, faces, f.capacity, bad_points);
        bad_points = f.points;
        bad_points[0].capacity_weight = -1;
        reject(cells, faces, f.capacity, bad_points);
        cells[0] = std::numeric_limits<double>::quiet_NaN();
        reject(cells, faces, f.capacity, f.points);
    });
    return suite.finish();
}
