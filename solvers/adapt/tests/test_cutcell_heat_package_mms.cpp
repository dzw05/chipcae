#include "chipcae/adapt/cutcell/vem2.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <limits>

using namespace package_study;
namespace {
constexpr double height = .0012;
// T'=0 at z=.0006 and .001; the other material interfaces are vertical.
// This global cubic therefore has continuous k grad(T).n without a face source.
double exact(const Vec3& x, bool zero_material) {
    const double t = x[2] / height;
    if (zero_material)
        return t < .5 ? (.5 - t) * (.5 - t) : 0.;
    return 1 + t * (5. / 12 + t * (-2. / 3 + t / 3));
}
Vec3 gradient(const Vec3& x, bool zero_material) {
    const double t = x[2] / height;
    if (zero_material)
        return {0, 0, t < .5 ? 2 * (t - .5) / height : 0.};
    return {0, 0, (t - .5) * (t - 5. / 6) / height};
}
struct Row {
    double l2{}, h1{}, maximum{}, h{};
    std::size_t dofs{};
};
} // namespace
int main() {
    try {
        unsigned last = 2;
        if (const auto* value = std::getenv("CHIPCAE_CUTCELL_MMS_LEVEL")) {
            last = static_cast<unsigned>(std::stoul(value));
            test::require(last == 2 || last == 3, "MMS requires L0-L2, optional L3");
        }
        for (bool zero_material : {false, true}) {
            Fixture f;
            std::vector<Row> rows;
            std::cout << std::setprecision(17);
            for (unsigned level = 0; level <= last; ++level) {
                const auto start = std::chrono::steady_clock::now();
                const auto mesh = build_mesh(f.background, f.geometry);
                test::require(bool(mesh), mesh.error.c_str());
                const auto& m = *mesh.value;
                for (const auto& face : m.faces) {
                    if (face.owners.size() != 2)
                        continue;
                    const auto a = m.cells[face.owners[0]].material;
                    const auto b = m.cells[face.owners[1]].material;
                    if (a == b)
                        continue;
                    const double jump = (f.heat.materials.at(a).conductivity -
                                         f.heat.materials.at(b).conductivity) *
                                        dot(gradient(face.centroid, zero_material), face.normal);
                    test::require(std::abs(jump) < 1e-12 * 150 / height,
                                  "manufactured heat flux is discontinuous at material interface");
                }
                const auto boundary = boundary_vertices(m);
                auto p = f.heat;
                p.dirichlet = [&boundary, zero_material](std::size_t v,
                                                         const Vec3& x,
                                                         std::size_t) -> std::optional<double> {
                    return boundary[v] ? std::optional<double>(exact(x, zero_material))
                                       : std::nullopt;
                };
                p.source = [&p, zero_material](const Vec3& x, int material) {
                    if (zero_material)
                        return material == 1
                                   ? -2 * p.materials.at(material).conductivity / (height * height)
                                   : 0.;
                    return -p.materials.at(material).conductivity * (2 * x[2] / height - 4. / 3) /
                           (height * height);
                };
                p.neumann = {};
                const auto solution = solve_heat(m, p);
                test::require(bool(solution), solution.error.c_str());
                const auto& s = *solution.value;
                Row row;
                double volume = 0, min_volume = 1, aspect = 0;
                for (std::size_t e = 0; e < m.cells.size(); ++e) {
                    const auto& c = m.cells[e];
                    volume += c.volume;
                    min_volume = std::min(min_volume, c.volume / c.background_volume);
                    Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
                    for (auto v : c.vertices) {
                        row.maximum = std::max(
                            row.maximum,
                            std::abs(s.field.nodal[v] - exact(m.vertices[v], zero_material)));
                        for (std::size_t d = 0; d < 3; ++d) {
                            lo[d] = std::min(lo[d], m.vertices[v][d]);
                            hi[d] = std::max(hi[d], m.vertices[v][d]);
                        }
                    }
                    const auto width = hi - lo;
                    aspect = std::max(aspect,
                                      *std::max_element(width.begin(), width.end()) /
                                          *std::min_element(width.begin(), width.end()));
                    row.l2 += k2::integrate_cell(m, e, [&](const Vec3& x) {
                        const double error =
                            s.field.value(e, s.projection[e], x) - exact(x, zero_material);
                        return error * error;
                    });
                    row.h1 += k2::integrate_cell(m, e, [&](const Vec3& x) {
                        const auto error = s.field.gradient[0][e] - gradient(x, zero_material);
                        return dot(error, error);
                    });
                }
                row.l2 = std::sqrt(row.l2);
                row.h1 = std::sqrt(row.h1);
                row.h = std::cbrt(volume / static_cast<double>(m.cells.size()));
                row.dofs = s.free_dofs.size();
                const auto rss = process_peak_rss_mib();
                test::require(bool(rss) && *rss.value < 2048, "package heat MMS RSS >=2 GiB");
                std::cout << "heat_package_mms case=" << (zero_material ? "ZERO_UPPER" : "CUBIC")
                          << " L=" << level << " cells=" << m.cells.size()
                          << " merged=" << m.merged_count << " DOF=" << row.dofs << " h=" << row.h
                          << " L2=" << row.l2 << " H1=" << row.h1 << " max=" << row.maximum
                          << " min_volume_ratio=" << min_volume << " max_bbox_aspect=" << aspect
                          << " iterations=" << s.iterations << " residual=" << s.relative_residual
                          << " peakMiB=" << *rss.value << " seconds="
                          << std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
                                 .count();
                if (!rows.empty()) {
                    const auto& previous = rows.back();
                    const double ratio = std::log(previous.h / row.h);
                    const double dof_ratio = std::log(static_cast<double>(row.dofs) /
                                                      static_cast<double>(previous.dofs));
                    std::cout << " pL2=" << std::log(previous.l2 / row.l2) / ratio
                              << " pH1=" << std::log(previous.h1 / row.h1) / ratio
                              << " pDOF_L2=" << 3 * std::log(previous.l2 / row.l2) / dof_ratio
                              << " pDOF_H1=" << 3 * std::log(previous.h1 / row.h1) / dof_ratio;
                }
                std::cout << std::endl;
                rows.push_back(row);
                if (level < last) {
                    std::vector<Request> requests;
                    for (const auto& leaf : f.background.leaves())
                        requests.push_back({leaf.id, Split::Octree});
                    const auto refined = f.background.refine(requests);
                    test::require(bool(refined), refined.error.c_str());
                }
            }
            const auto& coarse = rows[rows.size() - 2];
            const auto& fine = rows.back();
            const double ratio = std::log(coarse.h / fine.h);
            test::require(std::log(coarse.l2 / fine.l2) / ratio >= 1.7,
                          "package heat MMS finest L2 order <1.7");
            test::require(std::log(coarse.h1 / fine.h1) / ratio >= .7,
                          "package heat MMS finest H1 order <0.7");
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
