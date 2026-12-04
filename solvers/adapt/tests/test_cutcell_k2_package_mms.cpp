#include "chipcae/adapt/cutcell/vem2.hpp"
#include "cutcell_fine_operator.hpp"
#include "package_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <numeric>
using namespace package_study;
namespace {
constexpr Vec3 length{.01, .01, .0012}, amplitude{1e-6, .4e-6, -.3e-6}, tg{30, -20, 70};
double exact(const Vec3& x) {
    double v = 1;
    for (std::size_t d = 0; d < 3; ++d)
        v += std::pow(x[d] / length[d], 3);
    return v;
}
Vec3 gradient(const Vec3& x) {
    Vec3 g{};
    for (std::size_t d = 0; d < 3; ++d)
        g[d] = 3 * x[d] * x[d] / std::pow(length[d], 3);
    return g;
}
double temperature(const Vec3& x) {
    return 2 + dot(tg, x);
}
Vec3 exact_traction(const Material& m, const Vec3& x, const Vec3& n) {
    const auto g = gradient(x);
    const double mu = m.young / (2 * (1 + m.poisson));
    const double la = m.young * m.poisson / ((1 + m.poisson) * (1 - 2 * m.poisson));
    const double ca = m.young * m.expansion / (1 - 2 * m.poisson);
    return n * (la * dot(amplitude, g) - ca * temperature(x)) + amplitude * (mu * dot(g, n)) +
           g * (mu * dot(amplitude, n));
}
// Evaluate the retained Pi polynomial without allocating a Basis per quadrature point.
double projected(const k2::Polynomial& p, const Vec3& x, std::size_t d) {
    Vec3 y{};
    for (std::size_t i = 0; i < 3; ++i)
        y[i] = (x[i] - p.origin[i]) * p.inverse_size[i];
    const auto& c = p.coefficients[d];
    return c[0] + c[1] * y[0] + c[2] * y[1] + c[3] * y[2] + c[4] * y[0] * y[0] +
           c[5] * y[1] * y[1] + c[6] * y[2] * y[2] + c[7] * y[0] * y[1] + c[8] * y[1] * y[2] +
           c[9] * y[0] * y[2];
}
Vec3 projected_gradient(const k2::Polynomial& p, const Vec3& x, std::size_t d) {
    Vec3 y{};
    for (std::size_t i = 0; i < 3; ++i)
        y[i] = (x[i] - p.origin[i]) * p.inverse_size[i];
    const auto& c = p.coefficients[d];
    return {(c[1] + 2 * c[4] * y[0] + c[7] * y[1] + c[9] * y[2]) * p.inverse_size[0],
            (c[2] + 2 * c[5] * y[1] + c[7] * y[0] + c[8] * y[2]) * p.inverse_size[1],
            (c[3] + 2 * c[6] * y[2] + c[8] * y[1] + c[9] * y[0]) * p.inverse_size[2]};
}
double geometry_probe(const Mesh& mesh, unsigned level) {
    std::vector<std::pair<double, std::size_t>> sizes;
    std::vector<Vec3> widths;
    double taylor_error = 0;
    for (std::size_t e = 0; e < mesh.cells.size(); ++e) {
        Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
        for (const auto v : mesh.cells[e].vertices)
            for (std::size_t d = 0; d < 3; ++d) {
                lo[d] = std::min(lo[d], mesh.vertices[v][d]);
                hi[d] = std::max(hi[d], mesh.vertices[v][d]);
            }
        widths.push_back(hi - lo);
        sizes.emplace_back(norm(widths.back()), e);
        taylor_error += k2::integrate_cell(mesh, e, [&](const Vec3& x) {
            double remainder = 0;
            // The exact local Taylor remainder of this cubic.
            for (std::size_t d = 0; d < 3; ++d)
                remainder += std::pow((x[d] - mesh.cells[e].centroid[d]) / length[d], 3);
            return dot(amplitude, amplitude) * remainder * remainder;
        });
    }
    std::sort(sizes.rbegin(), sizes.rend());
    for (std::size_t k = 0; k < std::min<std::size_t>(5, sizes.size()); ++k) {
        const auto e = sizes[k].second;
        const auto& c = mesh.cells[e];
        std::cout << "geometry_probe L=" << level << " rank=" << k << " cell=" << e
                  << " material=" << c.material << " diagonal=" << sizes[k].first
                  << " width=" << widths[e][0] << '/' << widths[e][1] << '/' << widths[e][2]
                  << " leaves=" << c.leaves.size() << " pieces=" << c.pieces.size()
                  << " volume=" << c.volume << " ratio=" << c.volume / c.background_volume
                  << std::endl;
    }
    std::cout << "geometry_Taylor_L2 L=" << level << " error=" << std::sqrt(taylor_error)
              << std::endl;
    return std::sqrt(taylor_error);
}
void projection_probe(const Mesh& mesh, const Materials& materials, unsigned level) {
    std::vector<std::array<double, 2>> values;
    std::array<double, 4> errors{}; // elastic cubic, scalar cubic, Taylor cubic, elastic P2
    double largest = 0, volume = 0;
    std::size_t worst = 0;
    const auto p2 = [](const Vec3& x) {
        double v = 1;
        for (std::size_t d = 0; d < 3; ++d)
            v += std::pow(x[d] / length[d], 2);
        return v;
    };
    const auto result = k2::detail::visit_mechanics_projections(
        mesh,
        materials,
        [&](std::size_t e,
            std::span<const k2::Dof> dofs,
            const k2::CellOperator& op,
            const k2::Polynomial& frame,
            const Matrix& scalar) {
            if (values.empty()) {
                values.resize(dofs.size());
                for (std::size_t i = 0; i < dofs.size(); ++i) {
                    const auto& dof = dofs[i];
                    values[i] = {exact(dof.point), p2(dof.point)};
                    for (std::size_t k = 0; k < 2; ++k) {
                        std::function<double(const Vec3&)> f = exact;
                        if (k != 0)
                            f = p2;
                        if (dof.kind == k2::DofKind::FaceMean)
                            values[i][k] = k2::integrate_face(mesh, mesh.faces[dof.entity], f) /
                                           mesh.faces[dof.entity].area;
                        else if (dof.kind == k2::DofKind::CellMean)
                            values[i][k] = k2::integrate_cell(mesh, dof.entity, f) /
                                           mesh.cells[dof.entity].volume;
                    }
                }
            }
            std::array<k2::Polynomial, 4> fields{frame, frame, frame, frame};
            for (std::size_t d = 0; d < 3; ++d) {
                for (std::size_t j = 0; j < 10; ++j) {
                    std::array<long double, 3> sums{};
                    for (std::size_t i = 0; i < op.ids.size(); ++i) {
                        sums[1] += static_cast<long double>(scalar(j, i)) * amplitude[d] *
                                   values[op.ids[i]][0];
                        for (std::size_t component = 0; component < 3; ++component) {
                            const long double weight = op.projection(10 * d + j, 3 * i + component);
                            sums[0] += weight * amplitude[component] * values[op.ids[i]][0];
                            sums[2] += weight * amplitude[component] * values[op.ids[i]][1];
                        }
                    }
                    fields[0].coefficients[d][j] = static_cast<double>(sums[0]);
                    fields[1].coefficients[d][j] = static_cast<double>(sums[1]);
                    fields[3].coefficients[d][j] = static_cast<double>(sums[2]);
                }
                auto& t = fields[2].coefficients[d];
                t[0] = amplitude[d] * exact(frame.origin);
                for (std::size_t k = 0; k < 3; ++k) {
                    const double size = 1 / frame.inverse_size[k];
                    t[1 + k] = amplitude[d] * 3 * std::pow(frame.origin[k], 2) * size /
                               std::pow(length[k], 3);
                    t[4 + k] =
                        amplitude[d] * 3 * frame.origin[k] * size * size / std::pow(length[k], 3);
                }
            }
            double contribution = 0;
            for (std::size_t k = 0; k < fields.size(); ++k) {
                const double value = k2::integrate_cell(mesh, e, [&](const Vec3& x) {
                    double v = 0;
                    for (std::size_t d = 0; d < 3; ++d)
                        v += std::pow(projected(fields[k], x, d) -
                                          amplitude[d] * (k == 3 ? p2(x) : exact(x)),
                                      2);
                    return v;
                });
                errors[k] += value;
                if (k == 0)
                    contribution = value;
            }
            if (contribution > largest) {
                largest = contribution;
                worst = e;
            }
            volume += mesh.cells[e].volume;
        });
    test::require(bool(result), result.error.c_str());
    const auto bounds = [&](const Cell& cell) {
        Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
        for (const auto vertex : cell.vertices)
            for (std::size_t d = 0; d < 3; ++d) {
                lo[d] = std::min(lo[d], mesh.vertices[vertex][d]);
                hi[d] = std::max(hi[d], mesh.vertices[vertex][d]);
            }
        return hi - lo;
    };
    double max_diagonal = 0;
    for (const auto& cell : mesh.cells)
        max_diagonal = std::max(max_diagonal, norm(bounds(cell)));
    const auto width = bounds(mesh.cells[worst]);
    std::cout << "projection_probe L=" << level << " cells=" << mesh.cells.size()
              << " h=" << std::cbrt(volume / static_cast<double>(mesh.cells.size()))
              << " elastic_cubic=" << std::sqrt(errors[0])
              << " scalar_cubic=" << std::sqrt(errors[1])
              << " Taylor_cubic=" << std::sqrt(errors[2]) << " elastic_P2=" << std::sqrt(errors[3])
              << " worst_cell=" << worst << " worst_material=" << mesh.cells[worst].material
              << " worst_centroid=" << mesh.cells[worst].centroid[0] << '/'
              << mesh.cells[worst].centroid[1] << '/' << mesh.cells[worst].centroid[2]
              << " worst_error_share=" << largest / errors[0] << " worst_bbox=" << width[0] << '/'
              << width[1] << '/' << width[2] << " worst_leaves=" << mesh.cells[worst].leaves.size()
              << " worst_pieces=" << mesh.cells[worst].pieces.size()
              << " max_bbox_diagonal=" << max_diagonal << std::endl;
}
} // namespace
int main() {
    try {
        test::require(std::abs(k2::detail::energy_amplitude(4.) - .5) < 1e-15,
                      "positive finite energy normalization");
        for (double energy : {0.,
                              -1.,
                              std::numeric_limits<double>::infinity(),
                              std::numeric_limits<double>::quiet_NaN()}) {
            bool rejected = false;
            try {
                (void)k2::detail::energy_amplitude(energy);
            } catch (const std::exception&) {
                rejected = true;
            }
            test::require(rejected, "nonpositive/nonfinite elastic energy must fail closed");
        }
        std::cout << "energy_amplitude_invalid_rejections=4 positive_energy4_amplitude=.5"
                  << std::endl;
        std::string control = std::getenv("CHIPCAE_CUTCELL_MMS_CONTROL")
                                  ? std::getenv("CHIPCAE_CUTCELL_MMS_CONTROL")
                                  : "REGISTERED";
        for (auto& c : control)
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - 'a' + 'A');
        test::require(control == "REGISTERED" || control == "HOMOGENEOUS",
                      "unknown diagnostic elastic contrast control");
        std::string operator_name = std::getenv("CHIPCAE_CUTCELL_MMS_OPERATOR")
                                        ? std::getenv("CHIPCAE_CUTCELL_MMS_OPERATOR")
                                        : "ASSEMBLED";
        for (auto& c : operator_name)
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - 'a' + 'A');
        test::require(operator_name == "ASSEMBLED" || operator_name == "CELLPACKED",
                      "unknown MMS operator");
        const auto operator_mode = operator_name == "ASSEMBLED"
                                       ? k2::detail::FineOperator::Assembled
                                       : k2::detail::FineOperator::CellPacked;
        Fixture f;
        unsigned last = 2;
        if (const auto* v = std::getenv("CHIPCAE_CUTCELL_MMS_LEVEL")) {
            last = static_cast<unsigned>(std::stoul(v));
            test::require(last == 2 || last == 3, "mechanics MMS requires L0-L2, optional L3");
        }
        std::vector<std::array<double, 4>> errors;
        std::vector<std::size_t> counts;
        std::vector<double> interpolation_errors;
        std::vector<std::array<double, 2>> geometry_errors;
        std::cout << std::setprecision(17);
        for (unsigned level = 0; level <= last; ++level) {
            const auto start = std::chrono::steady_clock::now();
            const auto mesh = build_mesh(f.background, f.geometry);
            test::require(bool(mesh), mesh.error.c_str());
            const auto& m = *mesh.value;
            if (std::getenv("CHIPCAE_CUTCELL_MMS_PROJECTION_ONLY")) {
                const auto available = k2::detail::available_memory_mib();
                test::require(bool(available) && *available.value >= 4096,
                              "projection probe requires4GiB available");
                if (std::getenv("CHIPCAE_CUTCELL_MMS_GEOMETRY_ONLY"))
                    geometry_errors.push_back(
                        {geometry_probe(m, level),
                         std::cbrt(volume(m.domain) / static_cast<double>(m.cells.size()))});
                else
                    projection_probe(m, f.mechanics.materials, level);
                if (level < last) {
                    std::vector<Request> requests;
                    for (const auto& leaf : f.background.leaves())
                        requests.push_back({leaf.id, Split::Octree});
                    const auto refined = f.background.refine(requests);
                    test::require(bool(refined), refined.error.c_str());
                }
                continue;
            }
            k2::Problem p;
            p.materials = f.mechanics.materials;
            if (control == "HOMOGENEOUS")
                for (auto& entry : p.materials) {
                    entry.second.young = 20e9;
                    entry.second.poisson = .3;
                }
            p.dirichlet = [&m](const Vec3& x, std::size_t d) -> std::optional<double> {
                for (std::size_t i = 0; i < 3; ++i)
                    if (std::abs(x[i] - m.domain.lower[i]) < 1e-14 ||
                        std::abs(x[i] - m.domain.upper[i]) < 1e-14)
                        return amplitude[d] * exact(x);
                return std::nullopt;
            };
            p.source = [&p](const Vec3& x, int id) {
                const auto& a = p.materials.at(id);
                const double mu = a.young / (2 * (1 + a.poisson));
                const double la = a.young * a.poisson / ((1 + a.poisson) * (1 - 2 * a.poisson));
                Vec3 h{}, force{};
                for (std::size_t d = 0; d < 3; ++d)
                    h[d] = 6 * x[d] / std::pow(length[d], 3);
                for (std::size_t d = 0; d < 3; ++d)
                    force[d] = -mu * amplitude[d] * (h[0] + h[1] + h[2]) -
                               (la + mu) * amplitude[d] * h[d] +
                               a.young * a.expansion / (1 - 2 * a.poisson) * tg[d];
                return force;
            };
            for (const auto& c : m.cells)
                p.delta_temperature.push_back(temperature(c.centroid));
            p.temperature_gradient.assign(m.cells.size(), tg);
            auto solved = k2::detail::solve_mechanics_with_interface_source(
                m,
                p,
                [&p](const Vec3& x, const Vec3& n, int a, int b) {
                    return exact_traction(p.materials.at(a), x, n) -
                           exact_traction(p.materials.at(b), x, n);
                },
                operator_mode,
                level == 3 ? static_cast<std::size_t>((8192ULL * 1048576) /
                                                      (sizeof(std::size_t) + sizeof(double)))
                           : std::size_t{40000000});
            test::require(bool(solved), solved.error.c_str());
            const auto& s = *solved.value;
            std::vector<double> interpolation(s.dofs.size());
            for (std::size_t i = 0; i < s.dofs.size(); ++i) {
                const auto& dof = s.dofs[i];
                interpolation[i] = exact(dof.point);
                if (dof.kind == k2::DofKind::FaceMean)
                    interpolation[i] = k2::integrate_face(m, m.faces[dof.entity], exact) /
                                       m.faces[dof.entity].area;
                else if (dof.kind == k2::DofKind::CellMean)
                    interpolation[i] =
                        k2::integrate_cell(m, dof.entity, exact) / m.cells[dof.entity].volume;
            }
            double interpolation_l2 = 0, mean_l2 = 0;
            double min_edge_ratio = 1;
            std::size_t max_vertices = 0;
            std::array<double, 3> material_l2{};
            double l2 = 0, h1 = 0, maximum = 0, volume = 0, min_volume = 1, aspect = 0;
            for (std::size_t i = 0; i < s.dofs.size(); ++i)
                if (s.dofs[i].kind == k2::DofKind::Vertex) {
                    Vec3 delta{};
                    for (std::size_t d = 0; d < 3; ++d)
                        delta[d] = s.values[3 * i + d] - amplitude[d] * exact(s.dofs[i].point);
                    maximum = std::max(maximum, norm(delta));
                }
            for (std::size_t e = 0; e < m.cells.size(); ++e) {
                const auto& c = m.cells[e];
                volume += c.volume;
                min_volume = std::min(min_volume, c.volume / c.background_volume);
                Vec3 lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
                for (auto v : c.vertices)
                    for (std::size_t d = 0; d < 3; ++d) {
                        lo[d] = std::min(lo[d], m.vertices[v][d]);
                        hi[d] = std::max(hi[d], m.vertices[v][d]);
                    }
                double diameter = 0, shortest = std::numeric_limits<double>::infinity();
                max_vertices = std::max(max_vertices, c.vertices.size());
                for (auto a : c.vertices)
                    for (auto b : c.vertices)
                        diameter = std::max(diameter, norm(m.vertices[a] - m.vertices[b]));
                for (const auto ref : c.faces) {
                    const auto& face = m.faces[ref.face];
                    for (std::size_t j = 0; j < face.vertices.size(); ++j)
                        shortest = std::min(
                            shortest,
                            norm(m.vertices[face.vertices[j]] -
                                 m.vertices[face.vertices[(j + 1) % face.vertices.size()]]));
                }
                min_edge_ratio = std::min(min_edge_ratio, shortest / diameter);
                const auto width = hi - lo;
                aspect = std::max(aspect,
                                  *std::max_element(width.begin(), width.end()) /
                                      *std::min_element(width.begin(), width.end()));
                const double cell_l2 = k2::integrate_cell(m, e, [&](const Vec3& x) {
                    double v = 0;
                    for (std::size_t d = 0; d < 3; ++d)
                        v += std::pow(projected(s.cells[e], x, d) - amplitude[d] * exact(x), 2);
                    return v;
                });
                l2 += cell_l2;
                material_l2[static_cast<std::size_t>(c.material - 1)] += cell_l2;
                const auto& op = s.system->cells[e];
                auto interpolated = s.cells[e];
                for (std::size_t d = 0; d < 3; ++d)
                    for (std::size_t j = 0; j < 10; ++j) {
                        long double coefficient = 0;
                        for (std::size_t i = 0; i < op.ids.size(); ++i)
                            for (std::size_t component = 0; component < 3; ++component)
                                coefficient += static_cast<long double>(
                                                   op.projection(10 * d + j, 3 * i + component)) *
                                               amplitude[component] * interpolation[op.ids[i]];
                        interpolated.coefficients[d][j] = static_cast<double>(coefficient);
                    }
                interpolation_l2 += k2::integrate_cell(m, e, [&](const Vec3& x) {
                    double value = 0;
                    for (std::size_t d = 0; d < 3; ++d)
                        value +=
                            std::pow(projected(interpolated, x, d) - amplitude[d] * exact(x), 2);
                    return value;
                });
                const auto mean = op.ids.back();
                for (std::size_t d = 0; d < 3; ++d)
                    mean_l2 +=
                        c.volume *
                        std::pow(s.values[3 * mean + d] - amplitude[d] * interpolation[mean], 2);
                h1 += k2::integrate_cell(m, e, [&](const Vec3& x) {
                    double v = 0;
                    for (std::size_t d = 0; d < 3; ++d) {
                        const auto g =
                            projected_gradient(s.cells[e], x, d) - gradient(x) * amplitude[d];
                        v += dot(g, g);
                    }
                    return v;
                });
            }
            const double h = std::cbrt(volume / static_cast<double>(m.cells.size()));
            interpolation_errors.push_back(std::sqrt(interpolation_l2));
            errors.push_back({std::sqrt(l2), std::sqrt(h1), maximum, h});
            counts.push_back(s.free_dofs);
            const auto rss = process_peak_rss_mib();
            test::require(bool(rss) && *rss.value < (last == 3 ? 15360 : 2048),
                          "mechanics MMS memory guard");
            const auto& row = errors.back();
            std::cout
                << "mech_package_mms control=" << control << " operator=" << operator_name
                << " L=" << level << " cells=" << m.cells.size() << " DOF=" << s.free_dofs
                << " h=" << h << " L2=" << row[0] << " H1=" << row[1]
                << " interpolation_L2=" << interpolation_errors.back()
                << " mean_L2=" << std::sqrt(mean_l2) << " material_L2=" << std::sqrt(material_l2[0])
                << '/' << std::sqrt(material_l2[1]) << '/' << std::sqrt(material_l2[2])
                << " max=" << maximum << " min_volume_ratio=" << min_volume
                << " max_bbox_aspect=" << aspect << " min_edge_over_diameter=" << min_edge_ratio
                << " max_cell_vertices=" << max_vertices << " iterations=" << s.iterations
                << " residual=" << s.relative_residual << " peakMiB=" << *rss.value << " seconds="
                << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (level) {
                const auto& prev = errors[level - 1];
                const double hr = std::log(prev[3] / h),
                             nr = std::log(static_cast<double>(counts[level]) /
                                           static_cast<double>(counts[level - 1]));
                std::cout << " pL2=" << std::log(prev[0] / row[0]) / hr
                          << " pH1=" << std::log(prev[1] / row[1]) / hr << " p_interpolation_L2="
                          << std::log(interpolation_errors[level - 1] /
                                      interpolation_errors[level]) /
                                 hr
                          << " pDOF_L2=" << 3 * std::log(prev[0] / row[0]) / nr
                          << " pDOF_H1=" << 3 * std::log(prev[1] / row[1]) / nr;
            }
            std::cout << std::endl;
            if (level == 2 && last == 3) {
                const auto available = k2::detail::available_memory_mib();
                test::require(bool(available), available.error.c_str());
                test::require(*rss.value <= 1024, "L3 projected peak exceeds8GiB");
                const auto projected_peak = *rss.value * 8;
                std::cout << "MMS_L3_precheck projected_peak_MiB=" << projected_peak
                          << " available_MiB=" << *available.value << " setup_entry_budget="
                          << (8192ULL * 1048576) / (sizeof(std::size_t) + sizeof(double))
                          << std::endl;
                test::require(*available.value >= 4096 + projected_peak,
                              "L3 needs projected peak plus4GiB available margin");
            }
            if (level < last) {
                std::vector<Request> requests;
                for (const auto& leaf : f.background.leaves())
                    requests.push_back({leaf.id, Split::Octree});
                const auto r = f.background.refine(requests);
                test::require(bool(r), r.error.c_str());
            }
        }
        if (std::getenv("CHIPCAE_CUTCELL_MMS_PROJECTION_ONLY")) {
            if (!geometry_errors.empty()) {
                const auto& a = geometry_errors[geometry_errors.size() - 2];
                const auto& b = geometry_errors.back();
                const double order = std::log(a[0] / b[0]) / std::log(a[1] / b[1]);
                std::cout << "geometry_Taylor_finest_order=" << order << std::endl;
                test::require(order >= 2.7,
                              "merged geometry loses cubic Taylor approximation order");
            }
            std::cout << "projection diagnostic only; no global solve/order acceptance"
                      << std::endl;
            return 0;
        }
        const auto& a = errors[errors.size() - 2];
        const auto& b = errors.back();
        const double hr = std::log(a[3] / b[3]);
        test::require(std::log(a[0] / b[0]) / hr >= 2.7, "package k2 MMS L2 order <2.7");
        test::require(std::log(a[1] / b[1]) / hr >= 1.7, "package k2 MMS H1 order <1.7");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
