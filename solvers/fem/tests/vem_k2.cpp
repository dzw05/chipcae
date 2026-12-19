#include "../../../apps/chipcae-solve/src/kokkos_session.hpp"
#include "vem_k2_solve.hpp"
#include "vem_k2_wire.hpp"
#include "vem_prism_k2.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

using namespace chipcae::fem::detail;
namespace {
constexpr double kPatchTolerance = 2e-10;
constexpr double kTraceTolerance = 3e-12;
constexpr double kEnergyTolerance = 3e-10;
constexpr double kTractionTolerance = 4e-10;
constexpr double kPositiveEnergy = 1e-12;
constexpr double kGeometryMismatch = 1e-4;
// Predeclared k=2 slack: 0.5 order below L2 displacement 3 and stress 2.
// Applied to EVERY adjacent refinement pair, never fitted to archived runs.
constexpr double kPreAsymptoticSlack = 0.5;
constexpr double kMinimumDisplacementOrder = 3.0 - kPreAsymptoticSlack;
constexpr double kMinimumStressOrder = 2.0 - kPreAsymptoticSlack;
constexpr double kMinimumRateError = 1e-14;
constexpr double kMaximumFineDisplacementError = 2e-3;
constexpr double kMaximumFineStressError = 2e-2;
// Algebraic stopping target of the test-owned PCG; far below the R5 ceiling 1e-7
// so the measured discretization rates are not polluted by solver error.
constexpr double kHoleSolveTolerance = 1e-12;
using Gradient = std::array<K2Point, 3>;

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
void near(double actual, double expected, double tolerance, const std::string& message) {
    require(std::isfinite(actual) && std::isfinite(expected) &&
                std::abs(actual - expected) <= tolerance * (1.0 + std::abs(expected)),
            message + ": " + std::to_string(actual) + " vs " + std::to_string(expected));
}
template <class T>
T take(chipcae::mesh::Expected<T> result) {
    if (!result) {
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    }
    return std::move(result.value());
}
template <class T>
void rejected(const chipcae::mesh::Expected<T>& result) {
    require(!result, "invalid data must fail closed");
    require(result.error().path.starts_with("vem/") && !result.error().reason.empty(),
            "missing VEM error path/reason");
}
K2Point plus(K2Point a, const K2Point& b, double factor = 1) {
    for (std::size_t d = 0; d < 3; ++d) {
        a[d] += factor * b[d];
    }
    return a;
}
K2Point times(K2Point a, double scale) {
    for (auto& v : a) {
        v *= scale;
    }
    return a;
}
double dot(const K2Point& a, const K2Point& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
K2Point cross(const K2Point& a, const K2Point& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
// Independent five-point Gauss rule, expressed algebraically, unlike the
// kernel's four-point rule. All oracles below are analytic fields/integrals.
const double kRoot = std::sqrt(10.0 / 7.0);
const std::array<double, 5> kTestX{(1 - std::sqrt(5 + 2 * kRoot) / 3) / 2,
                                   (1 - std::sqrt(5 - 2 * kRoot) / 3) / 2,
                                   0.5,
                                   (1 + std::sqrt(5 - 2 * kRoot) / 3) / 2,
                                   (1 + std::sqrt(5 + 2 * kRoot) / 3) / 2};
const std::array<double, 5> kTestW{(322 - 13 * std::sqrt(70.0)) / 1800,
                                   (322 + 13 * std::sqrt(70.0)) / 1800,
                                   64.0 / 225,
                                   (322 + 13 * std::sqrt(70.0)) / 1800,
                                   (322 - 13 * std::sqrt(70.0)) / 1800};

template <class F>
void integrate_face(const std::vector<K2Point>& ring, F function) {
    // Independent oriented-fan expression for polygon integrals, including
    // signed triangles on concave rings. The kernel uses positive ear triangles.
    K2Point area_vector{};
    for (std::size_t i = 1; i + 1 < ring.size(); ++i) {
        area_vector =
            plus(area_vector, cross(plus(ring[i], ring[0], -1), plus(ring[i + 1], ring[0], -1)));
    }
    const auto normal = times(area_vector, 1 / std::sqrt(dot(area_vector, area_vector)));

    for (std::size_t t = 1; t + 1 < ring.size(); ++t) {
        const auto a = plus(ring[t], ring[0], -1), b = plus(ring[t + 1], ring[0], -1);
        const double jacobian = dot(cross(a, b), normal);
        for (std::size_t i = 0; i < 5; ++i) {
            for (std::size_t j = 0; j < 5; ++j) {
                function(plus(plus(ring[0], a, kTestX[i]), b, (1 - kTestX[i]) * kTestX[j]),
                         jacobian * (1 - kTestX[i]) * kTestW[i] * kTestW[j]);
            }
        }
    }
}
template <class F>
void integrate_cell(const PrismK2Element& element, F function) {
    const double z0 = element.faces[0].corners[0][2], z1 = element.faces[1].corners[0][2];
    integrate_face(element.faces[0].corners, [&](K2Point p, double area) {
        for (std::size_t k = 0; k < 5; ++k) {
            p[2] = z0 + (z1 - z0) * kTestX[k];
            function(p, area * (z1 - z0) * kTestW[k]);
        }
    });
}
std::vector<double> samples(const PrismK2Element& element, const K2Field& field) {
    std::vector<double> u(3 * (element.boundary_dofs + 1));
    const std::size_t points = 5 * (element.faces.size() - 2);
    for (std::size_t a = 0; a < points; ++a) {
        const auto value = field(element.dof_points[a]);
        for (std::size_t d = 0; d < 3; ++d) {
            u[3 * a + d] = value[d];
        }
    }
    for (const auto& face : element.faces) {
        K2Point integral{};
        double area = 0;
        integrate_face(face.corners, [&](const K2Point& p, double w) {
            integral = plus(integral, field(p), w);
            area += w;
        });
        for (std::size_t d = 0; d < 3; ++d) {
            u[3 * face.dofs.back() + d] = integral[d] / area;
        }
    }
    K2Point integral{};
    double volume = 0;
    integrate_cell(element, [&](const K2Point& p, double w) {
        integral = plus(integral, field(p), w);
        volume += w;
    });
    for (std::size_t d = 0; d < 3; ++d) {
        u[u.size() - 3 + d] = integral[d] / volume;
    }
    return u;
}
std::vector<double> action(const K2Matrix& matrix, std::span<const double> u) {
    require(matrix.cols == u.size(), "matrix size");
    std::vector<double> result(matrix.rows);
    for (std::size_t i = 0; i < matrix.rows; ++i) {
        for (std::size_t j = 0; j < matrix.cols; ++j) {
            result[i] += matrix(i, j) * u[j];
        }
    }
    return result;
}
double inner(std::span<const double> a, std::span<const double> b) {
    require(a.size() == b.size(), "inner-product size");
    double result = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        result += a[i] * b[i];
    }
    return result;
}
void add_load(std::vector<double>& a, const std::vector<double>& b) {
    require(a.size() == b.size(), "load size");
    for (std::size_t i = 0; i < a.size(); ++i) {
        a[i] += b[i];
    }
}
Gradient stress(const Gradient& gradient, double young, double poisson) {
    const double mu = young / (2 * (1 + poisson));
    const double lambda = young * poisson / ((1 + poisson) * (1 - 2 * poisson));
    const double divergence = gradient[0][0] + gradient[1][1] + gradient[2][2];
    Gradient result{};
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            result[i][j] =
                mu * (gradient[i][j] + gradient[j][i]) + (i == j ? lambda * divergence : 0);
        }
    }
    return result;
}
K2Point traction(const Gradient& sigma, const K2Point& normal) {
    return {dot(sigma[0], normal), dot(sigma[1], normal), dot(sigma[2], normal)};
}
PrismK2Input cube() {
    return {{{0, 0}, {1, 0}, {1, 1}, {0, 1}}, 0, 1, 7, 0.23};
}
K2Point quadratic(const K2Point& p) {
    const auto [x, y, z] = p;
    return {x * x + y * z + 2 * x, y * y + x * z - y, z * z + x * y + z / 2};
}
Gradient quadratic_gradient(const K2Point& p) {
    return {{{2 * p[0] + 2, p[2], p[1]}, {p[2], 2 * p[1] - 1, p[0]}, {p[1], p[0], 2 * p[2] + 0.5}}};
}
Gradient projected_gradient(const PrismK2Element& e, std::span<const double> u, const K2Point& p) {
    const K2Point r = times(plus(p, e.center, -1), 1 / e.scale);
    const std::array<double, 4> basis{1, r[0], r[1], r[2]};
    Gradient g{};
    for (std::size_t c = 0; c < 3; ++c) {
        for (std::size_t d = 0; d < 3; ++d) {
            for (std::size_t i = 0; i < 4; ++i) {
                for (std::size_t a = 0; a < u.size() / 3; ++a) {
                    g[c][d] += basis[i] * e.gradient_projection[d](i, a) * u[3 * a + c];
                }
            }
        }
    }
    return g;
}
K2Point projected_value(const PrismK2Element& e, std::span<const double> u, const K2Point& p) {
    const auto r = times(plus(p, e.center, -1), 1 / e.scale);
    const std::array<double, 10> basis{1,
                                       r[0],
                                       r[1],
                                       r[2],
                                       r[0] * r[0],
                                       r[0] * r[1],
                                       r[0] * r[2],
                                       r[1] * r[1],
                                       r[1] * r[2],
                                       r[2] * r[2]};
    K2Point value{};
    for (std::size_t c = 0; c < 3; ++c) {
        for (std::size_t i = 0; i < 10; ++i) {
            for (std::size_t a = 0; a < u.size() / 3; ++a) {
                value[c] += basis[i] * e.displacement_projection(i, a) * u[3 * a + c];
            }
        }
    }
    return value;
}
// Catches a k=1 substitution, missing face/cell moments, wrong Green-identity
// signs, spurious stabilization on P2, incorrect elasticity, or fake condensation.
void patch() {
    double maximum_error = 0;
    for (auto cell :
         {cube(),
          PrismK2Input{{{0, 0}, {1, 0}, {0.2, 0.8}}, -0.1, 0.7, 9, 0.2},
          PrismK2Input{{{0, 0}, {1, 0}, {1.3, 0.6}, {0.7, 1.1}, {0, 0.8}}, 0, 0.6, 3, 0.28},
          PrismK2Input{{{2, 3}, {3, 3}, {3.2, 3.8}, {2.1, 4}}, 1, 1.4, 6, -0.1},
          PrismK2Input{{{0, 0}, {2, 0}, {2, 1}, {1, 1}, {1, 2}, {0, 2}}, 0, 0.5, 5, 0.2},
          PrismK2Input{{{0, 0}, {1, 0}, {0.2, 0.2}, {0, 1}}, 0, 0.5, 5, 0.2}}) {
        auto element = take(prism_element_k2(cell));
        require(element.displacement_projection.rows == 10, "missing quadratic projector");
        const auto u = samples(element, quadratic);
        const double mu = cell.young / (2 * (1 + cell.poisson));
        const double lambda =
            cell.young * cell.poisson / ((1 + cell.poisson) * (1 - 2 * cell.poisson));
        auto load = take(prism_k2_body_load(element, [=](const K2Point&) {
            const double force = -(2 * lambda + 4 * mu);
            return K2Point{force, force, force};
        }));
        for (std::size_t f = 0; f < element.faces.size(); ++f) {
            add_load(load, take(prism_k2_face_load(element, f, [&](const K2Point& p) {
                         return traction(stress(quadratic_gradient(p), cell.young, cell.poisson),
                                         element.faces[f].normal);
                     })));
        }
        const auto ku = action(element.stiffness, u);
        double energy = 0;
        integrate_cell(element, [&](const K2Point& p, double w) {
            const auto g = quadratic_gradient(p), s = stress(g, cell.young, cell.poisson);
            const auto projected = projected_gradient(element, u, p);
            const auto value = projected_value(element, u, p), exact = quadratic(p);
            for (std::size_t i = 0; i < 3; ++i) {
                near(value[i], exact[i], kPatchTolerance, "quadratic displacement");
                for (std::size_t j = 0; j < 3; ++j) {
                    near(projected[i][j], g[i][j], kPatchTolerance, "quadratic gradient");
                    energy += w * g[i][j] * s[i][j];
                }
            }
        });
        near(inner(u, ku), energy, kEnergyTolerance, "independent analytic elastic energy");
        for (std::size_t i = 0; i < u.size(); ++i) {
            maximum_error = std::max(maximum_error, std::abs(ku[i] - load[i]));
            near(ku[i], load[i], kPatchTolerance, "quadratic weak equilibrium");
            for (std::size_t j = 0; j < u.size(); ++j) {
                near(element.stiffness(i, j), element.stiffness(j, i), kPatchTolerance, "symmetry");
            }
        }
        const auto boundary = std::span<const double>(u).first(u.size() - 3);
        const auto mean = take(prism_k2_recover_mean(element, boundary, load));
        const auto condensed_load = take(prism_k2_condense_load(element, load));
        const auto condensed_ku = action(element.condensed_stiffness, boundary);
        for (std::size_t d = 0; d < 3; ++d) {
            near(mean[d], u[u.size() - 3 + d], kPatchTolerance, "static mean recovery");
        }
        for (std::size_t i = 0; i < condensed_load.size(); ++i) {
            near(condensed_ku[i], condensed_load[i], kPatchTolerance, "Schur load equilibrium");
        }
        for (std::size_t mode = 0; mode < 6; ++mode) {
            auto rigid = samples(element, [=](const K2Point& p) {
                K2Point v{};
                if (mode < 3) {
                    v[mode] = 1;
                } else {
                    K2Point axis{};
                    axis[mode - 3] = 1;
                    v = cross(axis, p);
                }
                return v;
            });
            for (auto force : action(element.stiffness, rigid)) {
                near(force, 0, kPatchTolerance, "six rigid modes");
            }
        }
        // A non-polynomial dof residual must carry positive stabilized energy.
        std::vector<double> fluctuation(u.size());
        std::vector<double> scalar(element.boundary_dofs + 1);
        for (std::size_t a = 0; a < scalar.size(); ++a) {
            scalar[a] = std::sin(static_cast<double>(a + 1));
        }
        const auto coefficients = action(element.displacement_projection, scalar);
        const auto polynomial = action(element.polynomial_dofs, coefficients);
        for (std::size_t a = 0; a < scalar.size(); ++a) {
            fluctuation[3 * a] = scalar[a] - polynomial[a];
        }
        require(inner(fluctuation, action(element.stiffness, fluctuation)) > kPositiveEnergy,
                "unstabilized virtual kernel");
    }
    std::cout << "quadratic maximum weak-equilibrium error=" << maximum_error << '\n';
}
Hex27K2Patch empty_hex_patch() {
    Hex27K2Patch hex;
    for (std::size_t k = 0; k < 3; ++k) {
        for (std::size_t j = 0; j < 3; ++j) {
            for (std::size_t i = 0; i < 3; ++i) {
                hex.nodes.push_back({0.5 * i, 0.5 * j, 0.5 * k});
            }
        }
    }
    hex.faces.push_back({0, 3, 6, 9, 12, 15, 18, 21, 24});
    hex.stiffness = K2Matrix(81, 81);
    hex.load.resize(81);
    return hex;
}
PrismK2WireCell left_cube() {
    auto cell = cube();
    for (auto& p : cell.vertices) {
        p[0] -= 1;
    }
    return {cell, std::vector<double>(81)};
}
// Catches mean-as-center, loss of s^2*t^2, incorrect tensor order, and face
// rotations/reflections. All nine tensor monomials are evaluated off-node.
void trace() {
    const std::array<K2Point, 4> corners{{{0, 0, 0}, {2, 0, 0}, {2, 1, 0}, {0, 1, 0}}};
    auto map = take(q2_moment_trace(corners));
    constexpr std::array<double, 3> kSimpson{1.0 / 6, 2.0 / 3, 1.0 / 6};
    for (std::size_t i = 0; i < 9; ++i) {
        near(map.nodal_to_moments(8, i),
             kSimpson[i % 3] * kSimpson[i / 3],
             kTraceTolerance,
             "analytic tensor Simpson mean");
        for (std::size_t j = 0; j < 9; ++j) {
            double value = 0;
            for (std::size_t k = 0; k < 9; ++k) {
                value += map.moments_to_nodal(i, k) * map.nodal_to_moments(k, j);
            }
            near(value, i == j ? 1.0 : 0.0, kTraceTolerance, "reversible Q2 trace");
        }
    }
    // Independent nonaffine planar geometry: F(s,t)=(s*(2+t),t,0),
    // physical Jacobian 2+t and area 5/2. Simpson integrates L_j(t)*(2+t)
    // exactly. Omitting the Jacobian would return incorrect face means.
    const auto trapezoid = take(q2_moment_trace({{{0, 0, 0}, {2, 0, 0}, {3, 1, 0}, {0, 1, 0}}}));
    for (std::size_t i = 0; i < 9; ++i) {
        const double t = static_cast<double>(i / 3) / 2;
        near(trapezoid.nodal_to_moments(8, i),
             kSimpson[i % 3] * kSimpson[i / 3] * (2 + t) / 2.5,
             kTraceTolerance,
             "nonaffine physical Q2 mean");
    }
    const std::array<SharedQ2K2Face, 1> shared{{{0, 3, 0}}};
    auto prism = left_cube();
    const auto hex_original = empty_hex_patch();
    for (std::size_t orientation = 0; orientation < 8; ++orientation) {
        auto hex = hex_original;
        for (std::size_t t = 0; t < 3; ++t) {
            for (std::size_t s = 0; s < 3; ++s) {
                std::size_t i = orientation < 4 ? s : 2 - s, j = t;
                for (std::size_t r = 0; r < orientation % 4; ++r) {
                    const auto old_i = i;
                    i = 2 - j;
                    j = old_i;
                }
                hex.faces[0][s + 3 * t] = hex_original.faces[0][i + 3 * j];
            }
        }
        const auto assembly = take(assemble_prism_k2_patch(std::span(&prism, 1), hex, shared));
        require(assembly.constraints.size() == 9, "all Q2 trace dofs constrained");
        const auto& e = assembly.elements[0];
        for (unsigned a = 0; a <= 2; ++a) {
            for (unsigned b = 0; b <= 2; ++b) {
                const K2Field field = [=](const K2Point& p) {
                    return K2Point{std::pow(p[1], a) * std::pow(p[2], b), 0, 0};
                };
                const auto local = samples(e, field);
                std::vector<double> full(assembly.scalar_trace.rows);
                for (std::size_t i = 0; i < hex.nodes.size(); ++i) {
                    full[i] = field(hex.nodes[i])[0];
                }
                for (std::size_t i = 0; i < e.boundary_dofs; ++i) {
                    full[assembly.cell_boundary_nodes[0][i]] = local[3 * i];
                }
                std::vector<double> independent;
                for (auto node : assembly.independent_nodes) {
                    independent.push_back(full[node]);
                }
                const auto reconstructed = action(assembly.scalar_trace, independent);
                for (std::size_t i = 0; i < full.size(); ++i) {
                    near(reconstructed[i], full[i], kTraceTolerance, "oriented Q2 continuity");
                }
                const auto& face = e.faces[3];
                const auto face_map = take(q2_moment_trace(
                    {face.corners[0], face.corners[1], face.corners[2], face.corners[3]}));
                std::vector<double> moments(9);
                for (std::size_t i = 0; i < 9; ++i) {
                    moments[i] = reconstructed[assembly.cell_boundary_nodes[0][face.dofs[i]]];
                }
                const auto nodal = action(face_map.moments_to_nodal, moments);
                constexpr double kSampleS = 0.271, kSampleT = 0.613;
                const auto shapes = [](double x) {
                    return std::array<double, 3>{
                        (1 - x) * (1 - 2 * x), 4 * x * (1 - x), x * (2 * x - 1)};
                };
                const auto s = shapes(kSampleS), t = shapes(kSampleT);
                double actual = 0;
                for (std::size_t i = 0; i < 9; ++i) {
                    actual += s[i % 3] * t[i / 3] * nodal[i];
                }
                near(actual,
                     std::pow(kSampleS, a) * std::pow(kSampleT, b),
                     kTraceTolerance,
                     "off-node tensor trace");
            }
        }
    }
    // Two adjacent conforming prisms share their complete nine-dof Q2 face:
    // 27 Hex nodes + 26 + 26 - 9 shared prism dofs = 70 full nodes,
    // then nine constraints leave 61 independent nodes.
    auto second = left_cube();
    for (auto& p : second.geometry.vertices) {
        p[1] += 1;
    }
    const std::array<PrismK2WireCell, 2> prisms{prism, second};
    const auto joined = take(assemble_prism_k2_patch(prisms, hex_original, shared));
    require(joined.scalar_trace.rows == 70 && joined.independent_nodes.size() == 61,
            "conforming prism entities must be merged");
    const auto& first_face = joined.elements[0].faces[4];
    const auto& second_face = joined.elements[1].faces[2];
    for (auto first_dof : first_face.dofs) {
        bool found = false;
        for (auto second_dof : second_face.dofs) {
            found = found || joined.cell_boundary_nodes[0][first_dof] ==
                                 joined.cell_boundary_nodes[1][second_dof];
        }
        require(found, "complete shared prism face, including its mean");
    }
}

// Independent Hex27 test operator from tensor Lagrange polynomials, not the
// VEM kernel. This supplies the caller-owned Hex27 patch to the wire helper.
Hex27K2Patch manufactured_hex(double young, double poisson, double curvature) {
    auto hex = empty_hex_patch();
    const double mu = young / (2 * (1 + poisson));
    const double lambda = young * poisson / ((1 + poisson) * (1 - 2 * poisson));
    const double modulus = lambda + 2 * mu;
    const auto shapes = [](double s) {
        return std::array<double, 3>{(1 - s) * (1 - 2 * s), 4 * s * (1 - s), s * (2 * s - 1)};
    };
    const auto derivatives = [](double s) {
        return std::array<double, 3>{4 * s - 3, 4 - 8 * s, 4 * s - 1};
    };
    for (std::size_t k = 0; k < 5; ++k) {
        for (std::size_t j = 0; j < 5; ++j) {
            for (std::size_t i = 0; i < 5; ++i) {
                const auto sx = shapes(kTestX[i]), sy = shapes(kTestX[j]), sz = shapes(kTestX[k]);
                const auto dx = derivatives(kTestX[i]), dy = derivatives(kTestX[j]),
                           dz = derivatives(kTestX[k]);
                const double w = kTestW[i] * kTestW[j] * kTestW[k];
                std::array<K2Point, 27> gradients{};
                std::array<double, 27> values{};
                for (std::size_t n = 0; n < 27; ++n) {
                    const auto x = n % 3, y = (n / 3) % 3, z = n / 9;
                    values[n] = sx[x] * sy[y] * sz[z];
                    gradients[n] = {
                        dx[x] * sy[y] * sz[z], sx[x] * dy[y] * sz[z], sx[x] * sy[y] * dz[z]};
                    hex.load[3 * n] += w * values[n] * (-2 * curvature);
                }
                for (std::size_t a = 0; a < 27; ++a) {
                    for (std::size_t c = 0; c < 3; ++c) {
                        Gradient trial{};
                        trial[c] = gradients[a];
                        const auto sigma = stress(trial, young, poisson);
                        for (std::size_t b = 0; b < 27; ++b) {
                            for (std::size_t d = 0; d < 3; ++d) {
                                hex.stiffness(3 * b + d, 3 * a + c) +=
                                    w * dot(sigma[d], gradients[b]);
                            }
                        }
                    }
                }
            }
        }
    }
    // External Neumann faces only; x=0 is the two-sided internal interface.
    for (std::size_t axis = 0; axis < 3; ++axis) {
        for (std::size_t side = 0; side < 2; ++side) {
            if (axis == 0 && side == 0) {
                continue;
            }
            for (std::size_t i = 0; i < 5; ++i) {
                for (std::size_t j = 0; j < 5; ++j) {
                    K2Point p{};
                    p[axis] = static_cast<double>(side);
                    p[(axis + 1) % 3] = kTestX[i];
                    p[(axis + 2) % 3] = kTestX[j];
                    Gradient g{};
                    g[0][0] = (1 + 2 * curvature * p[0]) / modulus;
                    K2Point normal{};
                    normal[axis] = side == 0 ? -1 : 1;
                    const auto force = traction(stress(g, young, poisson), normal);
                    const auto x = shapes(p[0]), y = shapes(p[1]), z = shapes(p[2]);
                    for (std::size_t a = 0; a < 27; ++a) {
                        for (std::size_t d = 0; d < 3; ++d) {
                            hex.load[3 * a + d] += kTestW[i] * kTestW[j] * force[d] * x[a % 3] *
                                                   y[(a / 3) % 3] * z[a / 9];
                        }
                    }
                }
            }
        }
    }
    return hex;
}
// Catches a missing transpose in trace assembly, body-load condensation errors,
// or different traction sign/normal on the two materials. No computed solution
// is used as an oracle and no global solver path is attached.
void two_sided() {
    constexpr double kLeftYoung = 7, kLeftPoisson = 0.23, kLeftCurvature = 2;
    constexpr double kRightYoung = 19, kRightPoisson = 0.31, kRightCurvature = -1;
    PrismK2Input geometry{{{-1, 0}, {0, 0}, {0, 1}}, 0, 1, kLeftYoung, kLeftPoisson};
    const auto modulus = [](double e, double nu) {
        return e * (1 - nu) / ((1 + nu) * (1 - 2 * nu));
    };
    const K2Field left = [&](const K2Point& p) {
        return K2Point{
            (p[0] + kLeftCurvature * p[0] * p[0]) / modulus(kLeftYoung, kLeftPoisson), 0, 0};
    };
    const K2Field right = [&](const K2Point& p) {
        return K2Point{
            (p[0] + kRightCurvature * p[0] * p[0]) / modulus(kRightYoung, kRightPoisson), 0, 0};
    };
    auto element = take(prism_element_k2(geometry));
    auto load = take(prism_k2_body_load(
        element, [](const K2Point&) { return K2Point{-2 * kLeftCurvature, 0, 0}; }));
    for (std::size_t f = 0; f < element.faces.size(); ++f) {
        if (f == 3) {
            continue;
        }
        add_load(load, take(prism_k2_face_load(element, f, [&](const K2Point& p) {
                     Gradient g{};
                     g[0][0] = (1 + 2 * kLeftCurvature * p[0]) / modulus(kLeftYoung, kLeftPoisson);
                     return traction(stress(g, kLeftYoung, kLeftPoisson), element.faces[f].normal);
                 })));
    }
    PrismK2WireCell prism{geometry, load};
    const auto hex = manufactured_hex(kRightYoung, kRightPoisson, kRightCurvature);
    const std::array<SharedQ2K2Face, 1> shared{{{0, 3, 0}}};
    const auto assembly = take(assemble_prism_k2_patch(std::span(&prism, 1), hex, shared));
    std::vector<double> full(3 * assembly.scalar_trace.rows);
    for (std::size_t a = 0; a < hex.nodes.size(); ++a) {
        full[3 * a] = right(hex.nodes[a])[0];
    }
    const auto local = samples(element, left);
    for (std::size_t a = 0; a < element.boundary_dofs; ++a) {
        for (std::size_t d = 0; d < 3; ++d) {
            full[3 * assembly.cell_boundary_nodes[0][a] + d] = local[3 * a + d];
        }
    }
    std::vector<double> independent;
    for (auto a : assembly.independent_nodes) {
        independent.insert(independent.end(), full.begin() + 3 * a, full.begin() + 3 * a + 3);
    }
    auto residual = action(assembly.stiffness, independent);
    for (std::size_t i = 0; i < residual.size(); ++i) {
        residual[i] -= assembly.load[i];
    }
    const double relative =
        std::sqrt(inner(residual, residual) / inner(assembly.load, assembly.load));
    require(std::isfinite(relative) && relative <= kTractionTolerance,
            "two-sided manufactured equilibrium");
    // Independent unit traction: sigma_xx=(1+2*c*x), hence at x=0 it is 1
    // on both sides despite different E, nu and quadratic curvature.
    const auto interface_load =
        take(prism_k2_face_load(element, 3, [](const K2Point&) { return K2Point{1, 0, 0}; }));
    auto total_load = load;
    add_load(total_load, interface_load);
    const auto ku = action(element.stiffness, local);
    for (std::size_t i = 0; i < ku.size(); ++i) {
        near(ku[i], total_load[i], kTractionTolerance, "unit interface traction");
    }
    std::cout << "two-material assembled relative equilibrium defect=" << relative << '\n';
}

// A harmonic hole field u=(log(r),0,0), r=sqrt(x^2+y^2), on the square annulus
// [-2,2]^2\[-1,1]^2 extruded through z in [0,1]. There is no singularity in
// the material. Isotropic cubes refine all three directions; the domain is
// fixed. This is an interpolation/projected-stress gate, not a solved Kirsch
// benchmark. It exercises the assembly projectors at every hole-edge cell.
void rate() {
    const K2Field exact = [](const K2Point& p) {
        return K2Point{0.5 * std::log(p[0] * p[0] + p[1] * p[1]), 0, 0};
    };
    double previous_u = 0, previous_s = 0;
    for (int refinement : {1, 2, 4}) {
        const double h = 1.0 / refinement;
        double u_error = 0, s_error = 0, volume = 0;
        for (int ix = -2 * refinement; ix < 2 * refinement; ++ix) {
            for (int iy = -2 * refinement; iy < 2 * refinement; ++iy) {
                if (ix >= -refinement && ix < refinement && iy >= -refinement && iy < refinement) {
                    continue;
                }
                for (int iz = 0; iz < refinement; ++iz) {
                    PrismK2Input cell{{{ix * h, iy * h},
                                       {(ix + 1) * h, iy * h},
                                       {(ix + 1) * h, (iy + 1) * h},
                                       {ix * h, (iy + 1) * h}},
                                      iz * h,
                                      (iz + 1) * h,
                                      1,
                                      0.25};
                    const auto e = take(prism_element_k2(cell));
                    const auto u = samples(e, exact);
                    integrate_cell(e, [&](const K2Point& p, double w) {
                        const double r2 = p[0] * p[0] + p[1] * p[1];
                        Gradient g{};
                        g[0] = {p[0] / r2, p[1] / r2, 0};
                        const auto sigma = stress(g, cell.young, cell.poisson);
                        const auto recovered =
                            stress(projected_gradient(e, u, p), cell.young, cell.poisson);
                        const auto du = plus(projected_value(e, u, p), exact(p), -1);
                        u_error += w * dot(du, du);
                        for (std::size_t i = 0; i < 3; ++i) {
                            for (std::size_t j = 0; j < 3; ++j) {
                                const double error = recovered[i][j] - sigma[i][j];
                                s_error += w * error * error;
                            }
                        }
                        volume += w;
                    });
                }
            }
        }
        const double eu = std::sqrt(u_error / volume), es = std::sqrt(s_error / volume);
        require(std::isfinite(eu) && std::isfinite(es) && eu > kMinimumRateError &&
                    es > kMinimumRateError,
                "missing, nonfinite, or roundoff-only hole error");
        std::cout << "hole h=" << h << " displacement_RMS=" << eu << " stress_RMS=" << es;
        if (refinement > 1) {
            const double pu = std::log(previous_u / eu) / std::log(2.0);
            const double ps = std::log(previous_s / es) / std::log(2.0);
            std::cout << " p_u=" << pu << " p_stress=" << ps;
            require(std::isfinite(pu) && pu >= kMinimumDisplacementOrder, "k=2 displacement rate");
            require(std::isfinite(ps) && ps >= kMinimumStressOrder, "k=2 stress rate");
        }
        std::cout << '\n';
        previous_u = eu;
        previous_s = es;
    }
    require(previous_u <= kMaximumFineDisplacementError && previous_s <= kMaximumFineStressError,
            "fine hole-edge absolute error gate");
}

// Dense eliminated solve of the condensed k=2 operator. Bottom-vertex
// essentials kill rigid modes; free dofs must recover the exact quadratic
// interpolant, and the true residual must pass the R5-shaped door. The
// two-sided mixed patch is solved the same way against the manufactured
// piecewise-quadratic field, not against a computed oracle.
void solved_patch() {
    for (auto cell :
         {cube(),
          PrismK2Input{{{0, 0}, {1, 0}, {0.2, 0.8}}, -0.1, 0.7, 9, 0.2},
          PrismK2Input{{{0, 0}, {1, 0}, {1.3, 0.6}, {0.7, 1.1}, {0, 0.8}}, 0, 0.6, 3, 0.28},
          PrismK2Input{{{2, 3}, {3, 3}, {3.2, 3.8}, {2.1, 4}}, 1, 1.4, 6, -0.1},
          PrismK2Input{{{0, 0}, {2, 0}, {2, 1}, {1, 1}, {1, 2}, {0, 2}}, 0, 0.5, 5, 0.2},
          PrismK2Input{{{0, 0}, {1, 0}, {0.2, 0.2}, {0, 1}}, 0, 0.5, 5, 0.2}}) {
        auto element = take(prism_element_k2(cell));
        auto load = take(prism_k2_body_load(element, [=](const K2Point&) {
            const double mu = cell.young / (2 * (1 + cell.poisson));
            const double lambda =
                cell.young * cell.poisson / ((1 + cell.poisson) * (1 - 2 * cell.poisson));
            const double force = -(2 * lambda + 4 * mu);
            return K2Point{force, force, force};
        }));
        for (std::size_t f = 0; f < element.faces.size(); ++f) {
            add_load(load, take(prism_k2_face_load(element, f, [&](const K2Point& p) {
                         return traction(stress(quadratic_gradient(p), cell.young, cell.poisson),
                                         element.faces[f].normal);
                     })));
        }
        const auto exact = samples(element, quadratic);
        const auto condensed = take(prism_k2_condense_load(element, load));
        const auto boundary = std::span<const double>(exact).first(condensed.size());
        std::vector<PrismK2Essential> essentials;
        const std::size_t corners = cell.vertices.size();
        for (std::size_t a = 0; a < corners; ++a) {
            for (std::size_t d = 0; d < 3; ++d) {
                essentials.push_back({3 * a + d, boundary[3 * a + d]});
            }
        }
        const auto solved =
            take(solve_prism_k2(element.condensed_stiffness, condensed, essentials));
        require(solved.reason == 1, "k=2 solve reason");
        require(solved.true_residual_norm <= kK2TrueResidualDoor * solved.rhs_norm,
                "k=2 true residual door");
        for (std::size_t i = 0; i < boundary.size(); ++i) {
            near(solved.reduced[i], boundary[i], kPatchTolerance, "solved quadratic boundary");
        }
        const auto mean = take(prism_k2_recover_mean(element, solved.reduced, load));
        for (std::size_t d = 0; d < 3; ++d) {
            near(mean[d], exact[exact.size() - 3 + d], kPatchTolerance, "solved quadratic mean");
        }
        std::cout << "solved patch residual=" << solved.true_residual_norm
                  << " rhs=" << solved.rhs_norm << '\n';
    }
    rejected(solve_prism_k2(K2Matrix{}, {}, {}));
    const auto element = take(prism_element_k2(cube()));
    const auto load = take(prism_k2_condense_load(element, samples(element, quadratic)));
    rejected(solve_prism_k2(element.condensed_stiffness, load, {}));
    std::vector<PrismK2Essential> all;
    for (std::size_t i = 0; i < load.size(); ++i) {
        all.push_back({i, 0});
    }
    rejected(solve_prism_k2(element.condensed_stiffness, load, all));
    const std::array<PrismK2Essential, 2> duplicate{{{0, 0}, {0, 1}}};
    rejected(solve_prism_k2(element.condensed_stiffness, load, duplicate));
    auto nan_load = load;
    nan_load[0] = std::numeric_limits<double>::quiet_NaN();
    const std::array<PrismK2Essential, 3> bottom{{{0, 0}, {1, 0}, {2, 0}}};
    rejected(solve_prism_k2(element.condensed_stiffness, nan_load, bottom));
    // Zero RHS: explicit zero-solution branch, even for a singular free block.
    const auto zero = take(solve_prism_k2(
        K2Matrix(load.size(), load.size()), std::vector<double>(load.size(), 0.0), bottom));
    require(zero.reason == 1 && zero.true_residual_norm == 0 && zero.rhs_norm == 0,
            "zero-RHS branch reason and direct true residual");
    for (auto v : zero.reduced) {
        require(v == 0, "zero-RHS branch returns the zero solution");
    }
}

void solved_traction() {
    constexpr double kLeftYoung = 7, kLeftPoisson = 0.23, kLeftCurvature = 2;
    constexpr double kRightYoung = 19, kRightPoisson = 0.31, kRightCurvature = -1;
    PrismK2Input geometry{{{-1, 0}, {0, 0}, {0, 1}}, 0, 1, kLeftYoung, kLeftPoisson};
    const auto modulus = [](double e, double nu) {
        return e * (1 - nu) / ((1 + nu) * (1 - 2 * nu));
    };
    const K2Field left = [&](const K2Point& p) {
        return K2Point{
            (p[0] + kLeftCurvature * p[0] * p[0]) / modulus(kLeftYoung, kLeftPoisson), 0, 0};
    };
    const K2Field right = [&](const K2Point& p) {
        return K2Point{
            (p[0] + kRightCurvature * p[0] * p[0]) / modulus(kRightYoung, kRightPoisson), 0, 0};
    };
    auto element = take(prism_element_k2(geometry));
    auto load = take(prism_k2_body_load(
        element, [](const K2Point&) { return K2Point{-2 * kLeftCurvature, 0, 0}; }));
    for (std::size_t f = 0; f < element.faces.size(); ++f) {
        if (f == 3) {
            continue;
        }
        add_load(load, take(prism_k2_face_load(element, f, [&](const K2Point& p) {
                     Gradient g{};
                     g[0][0] = (1 + 2 * kLeftCurvature * p[0]) / modulus(kLeftYoung, kLeftPoisson);
                     return traction(stress(g, kLeftYoung, kLeftPoisson), element.faces[f].normal);
                 })));
    }
    PrismK2WireCell prism{geometry, load};
    const auto hex = manufactured_hex(kRightYoung, kRightPoisson, kRightCurvature);
    const std::array<SharedQ2K2Face, 1> shared{{{0, 3, 0}}};
    const auto assembly = take(assemble_prism_k2_patch(std::span(&prism, 1), hex, shared));
    // Exact independent values use samples() for VEM means (not point
    // evaluation at representative coordinates) and nodal Q2 values on Hex27.
    std::vector<double> full(3 * assembly.scalar_trace.rows);
    for (std::size_t a = 0; a < hex.nodes.size(); ++a) {
        full[3 * a] = right(hex.nodes[a])[0];
    }
    const auto local = samples(element, left);
    for (std::size_t a = 0; a < element.boundary_dofs; ++a) {
        for (std::size_t d = 0; d < 3; ++d) {
            full[3 * assembly.cell_boundary_nodes[0][a] + d] = local[3 * a + d];
        }
    }
    std::vector<char> bottom(assembly.scalar_trace.rows, 0);
    for (std::size_t a = 0; a < hex.nodes.size(); ++a) {
        if (std::abs(hex.nodes[a][2]) <= 1e-14) {
            bottom[a] = 1;
        }
    }
    const auto corners = geometry.vertices.size();
    for (std::size_t a = 0; a < corners; ++a) {
        bottom[assembly.cell_boundary_nodes[0][a]] = 1;
        bottom[assembly.cell_boundary_nodes[0][2 * corners + a]] = 1;
    }
    bottom[assembly.cell_boundary_nodes[0][element.faces[0].dofs.back()]] = 1;
    std::vector<double> exact;
    std::vector<PrismK2Essential> essentials;
    for (std::size_t i = 0; i < assembly.independent_nodes.size(); ++i) {
        const auto node = assembly.independent_nodes[i];
        exact.insert(exact.end(), full.begin() + 3 * node, full.begin() + 3 * node + 3);
        if (bottom[node]) {
            for (std::size_t d = 0; d < 3; ++d) {
                essentials.push_back({3 * i + d, full[3 * node + d]});
            }
        }
    }
    const auto solved = take(solve_prism_k2(assembly, essentials));
    require(solved.reason == 1, "mixed k=2 solve reason");
    require(solved.true_residual_norm <= kK2TrueResidualDoor * solved.rhs_norm,
            "mixed k=2 true residual door");
    for (std::size_t i = 0; i < exact.size(); ++i) {
        near(solved.reduced[i], exact[i], kPatchTolerance, "solved piecewise-quadratic trace");
    }
    std::cout << "solved traction residual=" << solved.true_residual_norm
              << " rhs=" << solved.rhs_norm << '\n';
}

void solve_cases() {
    solved_patch();
    solved_traction();
}

// Galerkin solve (not interpolation) on the draft's fixed hole domain:
// square annulus [-2,2]^2 \ [-1,1]^2, z in [0,1], cubes h=1,1/2,1/4 in all
// directions. Exact u=(log r,0,0); its elasticity body force is analytic:
// -div sigma = -(lambda+mu)((y^2-x^2)/r^4, -2xy/r^4, 0). Every exterior
// boundary dof (vertices, edge midpoints, normalized face means) carries the
// exact value; all interior dofs are solved by a test-owned sparse Jacobi-PCG
// on the assembled condensed operator. The R5 true residual door is checked
// on the assembled free system. Errors use the solved boundary dofs and the
// recovered cell means. The k=2 floors p_u>=2.5, p_stress>=1.5 and the fine
// RMS ceilings are the draft's predeclared constants; the k=1 0.8 is not used.
void hole_solve() {
    const K2Field exact = [](const K2Point& p) {
        return K2Point{0.5 * std::log(p[0] * p[0] + p[1] * p[1]), 0, 0};
    };
    double previous_u = 0, previous_s = 0;
    for (int refinement : {1, 2, 4}) {
        const double h = 1.0 / refinement;
        std::vector<PrismK2Element> elements;
        std::vector<PrismK2Input> cells;
        std::vector<std::vector<double>> loads;
        std::map<std::array<long long, 3>, std::size_t> ids;
        std::vector<std::vector<std::size_t>> maps;
        std::vector<K2Point> node_point;
        std::vector<double> node_value; // exact boundary value, x component per node*3
        std::vector<int> node_count;
        for (int ix = -2 * refinement; ix < 2 * refinement; ++ix) {
            for (int iy = -2 * refinement; iy < 2 * refinement; ++iy) {
                if (ix >= -refinement && ix < refinement && iy >= -refinement && iy < refinement) {
                    continue;
                }
                for (int iz = 0; iz < refinement; ++iz) {
                    PrismK2Input cell{{{ix * h, iy * h},
                                       {(ix + 1) * h, iy * h},
                                       {(ix + 1) * h, (iy + 1) * h},
                                       {ix * h, (iy + 1) * h}},
                                      iz * h,
                                      (iz + 1) * h,
                                      1,
                                      0.25};
                    auto e = take(prism_element_k2(cell));
                    const double mu = cell.young / (2 * (1 + cell.poisson));
                    const double lambda =
                        cell.young * cell.poisson / ((1 + cell.poisson) * (1 - 2 * cell.poisson));
                    auto load = take(prism_k2_body_load(e, [=](const K2Point& p) {
                        const double r2 = p[0] * p[0] + p[1] * p[1], r4 = r2 * r2;
                        return K2Point{-(lambda + mu) * (p[1] * p[1] - p[0] * p[0]) / r4,
                                       (lambda + mu) * 2 * p[0] * p[1] / r4,
                                       0};
                    }));
                    const auto values = samples(e, exact);
                    std::vector<std::size_t> map(e.boundary_dofs);
                    for (std::size_t a = 0; a < e.boundary_dofs; ++a) {
                        // Every dof representative (vertex, edge midpoint, face
                        // centroid) lies on the h/2 lattice and is unique per entity.
                        std::array<long long, 3> key{};
                        for (std::size_t d = 0; d < 3; ++d) {
                            const double s = 2 * e.dof_points[a][d] / h;
                            key[d] = std::llround(s);
                            require(std::abs(s - static_cast<double>(key[d])) <= 1e-9,
                                    "hole dof off the h/2 lattice");
                        }
                        auto [it, inserted] = ids.emplace(key, ids.size());
                        if (inserted) {
                            node_point.push_back(e.dof_points[a]);
                            node_value.insert(node_value.end(),
                                              values.begin() + 3 * a,
                                              values.begin() + 3 * a + 3);
                            node_count.push_back(0);
                        } else {
                            // Shared entity: identical representative point. Boundary
                            // values keep the first cell's quadrature of the exact mean.
                            for (std::size_t d = 0; d < 3; ++d) {
                                require(std::abs(node_point[it->second][d] - e.dof_points[a][d]) <=
                                            1e-12,
                                        "conforming shared k=2 dof point");
                            }
                        }
                        ++node_count[it->second];
                        map[a] = it->second;
                    }
                    elements.push_back(std::move(e));
                    cells.push_back(cell);
                    loads.push_back(std::move(load));
                    maps.push_back(std::move(map));
                }
            }
        }
        // Exterior boundary: outer square, hole square, z=0, z=1.
        const std::size_t nodes = node_point.size();
        std::vector<char> fixed(nodes, 0);
        for (std::size_t a = 0; a < nodes; ++a) {
            const auto& p = node_point[a];
            const double ax = std::abs(p[0]), ay = std::abs(p[1]);
            const bool outer = std::abs(std::max(ax, ay) - 2) <= 1e-12;
            const bool hole = std::abs(std::max(ax, ay) - 1) <= 1e-12;
            const bool lid = std::abs(p[2]) <= 1e-12 || std::abs(p[2] - 1) <= 1e-12;
            fixed[a] = outer || hole || lid;
        }
        std::vector<long long> free_id(3 * nodes, -1);
        std::size_t free_count = 0;
        for (std::size_t a = 0; a < nodes; ++a) {
            if (!fixed[a]) {
                for (std::size_t d = 0; d < 3; ++d) {
                    free_id[3 * a + d] = static_cast<long long>(free_count++);
                }
            }
        }
        require(free_count > 0, "hole solve has free dofs");
        std::vector<std::map<std::size_t, double>> rows(free_count);
        std::vector<double> rhs(free_count, 0.0);
        for (std::size_t c = 0; c < elements.size(); ++c) {
            const auto& e = elements[c];
            const auto condensed = take(prism_k2_condense_load(e, loads[c]));
            const std::size_t local = 3 * e.boundary_dofs;
            for (std::size_t i = 0; i < local; ++i) {
                const auto gi = free_id[3 * maps[c][i / 3] + i % 3];
                if (gi < 0) {
                    continue;
                }
                rhs[static_cast<std::size_t>(gi)] += condensed[i];
                for (std::size_t j = 0; j < local; ++j) {
                    const auto global = 3 * maps[c][j / 3] + j % 3;
                    const auto gj = free_id[global];
                    const double k = e.condensed_stiffness(i, j);
                    if (gj < 0) {
                        rhs[static_cast<std::size_t>(gi)] -= k * node_value[global];
                    } else {
                        rows[static_cast<std::size_t>(gi)][static_cast<std::size_t>(gj)] += k;
                    }
                }
            }
        }
        std::vector<std::size_t> offset{0}, column;
        std::vector<double> entry, diagonal(free_count, 0.0);
        for (std::size_t i = 0; i < free_count; ++i) {
            for (auto [j, v] : rows[i]) {
                column.push_back(j);
                entry.push_back(v);
                if (j == i) {
                    diagonal[i] = v;
                }
            }
            offset.push_back(column.size());
            require(diagonal[i] > 0 && std::isfinite(diagonal[i]), "positive k=2 diagonal");
        }
        rows.clear();
        const auto apply = [&](const std::vector<double>& x) {
            std::vector<double> y(free_count, 0.0);
            for (std::size_t i = 0; i < free_count; ++i) {
                for (std::size_t k = offset[i]; k < offset[i + 1]; ++k) {
                    y[i] += entry[k] * x[column[k]];
                }
            }
            return y;
        };
        std::vector<double> x(free_count, 0.0), r = rhs, z(free_count), q(free_count);
        for (std::size_t i = 0; i < free_count; ++i) {
            z[i] = r[i] / diagonal[i];
        }
        q = z;
        double rz = inner(r, z);
        const double rhs_norm = std::sqrt(inner(rhs, rhs));
        require(rhs_norm > 0 && std::isfinite(rhs_norm), "nonzero hole load");
        int iterations = 0;
        for (; iterations < 200000; ++iterations) {
            if (std::sqrt(inner(r, r)) <= kHoleSolveTolerance * rhs_norm) {
                break;
            }
            const auto aq = apply(q);
            const double alpha = rz / inner(q, aq);
            require(std::isfinite(alpha) && alpha > 0, "PCG breakdown (indefinite operator)");
            for (std::size_t i = 0; i < free_count; ++i) {
                x[i] += alpha * q[i];
                r[i] -= alpha * aq[i];
                z[i] = r[i] / diagonal[i];
            }
            const double next = inner(r, z);
            const double beta = next / rz;
            rz = next;
            for (std::size_t i = 0; i < free_count; ++i) {
                q[i] = z[i] + beta * q[i];
            }
        }
        auto residual = apply(x);
        for (std::size_t i = 0; i < free_count; ++i) {
            residual[i] -= rhs[i];
        }
        const double true_residual = std::sqrt(inner(residual, residual));
        require(std::isfinite(true_residual) && true_residual <= kK2TrueResidualDoor * rhs_norm,
                "hole solve true residual failed R5 door");
        std::vector<double> solution = node_value;
        for (std::size_t a = 0; a < 3 * nodes; ++a) {
            if (free_id[a] >= 0) {
                solution[a] = x[static_cast<std::size_t>(free_id[a])];
            }
        }
        double u_error = 0, s_error = 0, volume = 0;
        for (std::size_t c = 0; c < elements.size(); ++c) {
            const auto& e = elements[c];
            std::vector<double> u(3 * (e.boundary_dofs + 1));
            for (std::size_t a = 0; a < e.boundary_dofs; ++a) {
                for (std::size_t d = 0; d < 3; ++d) {
                    u[3 * a + d] = solution[3 * maps[c][a] + d];
                }
            }
            const auto mean = take(prism_k2_recover_mean(
                e, std::span<const double>(u).first(3 * e.boundary_dofs), loads[c]));
            for (std::size_t d = 0; d < 3; ++d) {
                u[3 * e.boundary_dofs + d] = mean[d];
            }
            integrate_cell(e, [&](const K2Point& p, double w) {
                const double r2 = p[0] * p[0] + p[1] * p[1];
                Gradient g{};
                g[0] = {p[0] / r2, p[1] / r2, 0};
                const auto sigma = stress(g, cells[c].young, cells[c].poisson);
                const auto recovered =
                    stress(projected_gradient(e, u, p), cells[c].young, cells[c].poisson);
                const auto du = plus(projected_value(e, u, p), exact(p), -1);
                u_error += w * dot(du, du);
                for (std::size_t i = 0; i < 3; ++i) {
                    for (std::size_t j = 0; j < 3; ++j) {
                        const double error = recovered[i][j] - sigma[i][j];
                        s_error += w * error * error;
                    }
                }
                volume += w;
            });
        }
        const double eu = std::sqrt(u_error / volume), es = std::sqrt(s_error / volume);
        require(std::isfinite(eu) && std::isfinite(es) && eu > kMinimumRateError &&
                    es > kMinimumRateError,
                "missing, nonfinite, or roundoff-only solved hole error");
        std::cout << "solved hole h=" << h << " cells=" << elements.size()
                  << " free_dofs=" << free_count << " pcg_iterations=" << iterations
                  << " true_relative_residual=" << true_residual / rhs_norm
                  << " displacement_RMS=" << eu << " stress_RMS=" << es;
        if (refinement > 1) {
            const double pu = std::log(previous_u / eu) / std::log(2.0);
            const double ps = std::log(previous_s / es) / std::log(2.0);
            std::cout << " p_u=" << pu << " p_stress=" << ps;
            require(std::isfinite(pu) && pu >= kMinimumDisplacementOrder,
                    "solved k=2 displacement rate");
            require(std::isfinite(ps) && ps >= kMinimumStressOrder, "solved k=2 stress rate");
        }
        std::cout << std::endl;
        previous_u = eu;
        previous_s = es;
    }
    require(previous_u <= kMaximumFineDisplacementError && previous_s <= kMaximumFineStressError,
            "solved fine hole-edge absolute error gate");
}

// Plane-strain Kirsch quarter plate at k=2 with a TRACTION-FREE hole edge; a
// real Galerkin solve. Displacement and stress are the Timoshenko & Goodier
// section 35 closed forms (plane strain, kappa=3-4nu), with
// sigma_zz=nu(sxx+syy), the 3-D C:eps closure for eps_zz=0. Fixed a priori
// (recorded before any run): [0,1]^2, a=0.3, one layer z in [0,h], u_z=0
// everywhere, u_x=0 on x=0, u_y=0 on y=0, exact Kirsch displacement on x=1 and
// y=1, hole edge natural (no load). Levels n=8,16,32. Hole polygon vertices =
// n^2/2 equal-angle points plus the exact circle/grid crossings, so the chord
// sagitta is O(h^4), far below the O(h^3) L2 displacement error. Gates: the
// draft k=2 floors p_u>=2.5 and p_stress>=1.5 on EVERY adjacent pair (never
// the k=1 0.8), strictly decreasing relative L2 errors, eta>=0.01 fail-closed,
// R5 true residual 1e-7, and the DOF budget 3*N_full<100000.
constexpr double kKirschRadius = 0.3, kKirschYoung = 1e9, kKirschPoisson = 0.28;
constexpr double kKirschSigma = 1e6, kKirschMinimumEta = 0.01;
constexpr std::size_t kKirschDofBudget = 100000;
constexpr double kKirschReferenceTolerance = 1e-6; // FD consistency, relative to sigma_inf

K2Point kirsch_u(const K2Point& p) {
    const double E = kKirschYoung, nu = kKirschPoisson, a = kKirschRadius;
    const double r = std::hypot(p[0], p[1]), theta = std::atan2(p[1], p[0]);
    const double ep = E / (1.0 - nu * nu), nup = nu / (1.0 - nu);
    const double ct = std::cos(theta), st = std::sin(theta), c2 = std::cos(2 * theta);
    const double a2 = a * a, r2 = r * r;
    const double ur = kKirschSigma / (2 * ep) *
                      ((1 - nup) * r + (1 + nup) * a2 / r +
                       ((1 + nup) * r + 4 * a2 / r - (1 + nup) * a2 * a2 / (r2 * r)) * c2);
    const double ut = -kKirschSigma / (2 * ep) *
                      ((1 + nup) * r + 2 * (1 - nup) * a2 / r + (1 + nup) * a2 * a2 / (r2 * r)) *
                      std::sin(2 * theta);
    return {ur * ct - ut * st, ur * st + ut * ct, 0};
}
Gradient kirsch_sigma(const K2Point& p) {
    const double a = kKirschRadius, s = kKirschSigma;
    const double r = std::hypot(p[0], p[1]), theta = std::atan2(p[1], p[0]);
    const double q2 = a * a / (r * r), q4 = q2 * q2, ct = std::cos(theta), st = std::sin(theta);
    const double srr = 0.5 * s * ((1 - q2) + (1 - 4 * q2 + 3 * q4) * std::cos(2 * theta));
    const double stt = 0.5 * s * ((1 + q2) - (1 + 3 * q4) * std::cos(2 * theta));
    const double srt = -0.5 * s * (1 + 2 * q2 - 3 * q4) * std::sin(2 * theta);
    const double sxx = srr * ct * ct + stt * st * st - 2 * srt * st * ct;
    const double syy = srr * st * st + stt * ct * ct + 2 * srt * st * ct;
    const double sxy = (srr - stt) * st * ct + srt * (ct * ct - st * st);
    return {{{sxx, sxy, 0}, {sxy, syy, 0}, {0, 0, kKirschPoisson * (sxx + syy)}}};
}
// Independent check that the two closed forms agree through C:eps (central
// differences), are divergence-free, and give zero traction on r=a.
void kirsch_reference_check() {
    const double d = 1e-6;
    for (const K2Point p : {K2Point{0.45, 0.1, 0}, K2Point{0.2, 0.5, 0}, K2Point{0.7, 0.7, 0}}) {
        Gradient g{};
        for (std::size_t j = 0; j < 2; ++j) {
            K2Point plus_p = p, minus_p = p;
            plus_p[j] += d;
            minus_p[j] -= d;
            const auto up = kirsch_u(plus_p), um = kirsch_u(minus_p);
            for (std::size_t i = 0; i < 3; ++i) {
                g[i][j] = (up[i] - um[i]) / (2 * d);
            }
        }
        const auto from_u = stress(g, kKirschYoung, kKirschPoisson), exact = kirsch_sigma(p);
        for (std::size_t i = 0; i < 3; ++i) {
            for (std::size_t j = 0; j < 3; ++j) {
                require(std::abs(from_u[i][j] - exact[i][j]) <=
                            kKirschReferenceTolerance * kKirschSigma,
                        "Kirsch displacement/stress closed forms disagree");
            }
        }
        // div sigma = 0 (no body force): central differences of the stress.
        for (std::size_t i = 0; i < 3; ++i) {
            double divergence = 0;
            for (std::size_t j = 0; j < 2; ++j) {
                K2Point plus_p = p, minus_p = p;
                plus_p[j] += d;
                minus_p[j] -= d;
                divergence += (kirsch_sigma(plus_p)[i][j] - kirsch_sigma(minus_p)[i][j]) / (2 * d);
            }
            require(std::abs(divergence) <= kKirschReferenceTolerance * kKirschSigma,
                    "Kirsch stress closed form is not divergence-free");
        }
    }
    for (int k = 0; k <= 8; ++k) {
        const double t = k * std::acos(-1.0) / 16;
        const K2Point n{std::cos(t), std::sin(t), 0};
        const auto force = traction(kirsch_sigma(times(n, kKirschRadius)), n);
        require(std::sqrt(dot(force, force)) <= 1e-9 * kKirschSigma, "Kirsch hole traction");
    }
}
void kirsch() {
    kirsch_reference_check();
    const double a = kKirschRadius;
    const K2Field exact = kirsch_u;
    double previous_u = 0, previous_s = 0;
    for (int n : {8, 16, 32}) {
        const double h = 1.0 / n;
        // Hole polygon: exact grid crossings plus n^2/2 equal-angle points.
        struct ArcPoint {
            double theta;
            std::array<double, 2> p;
            bool crossing;
        };
        std::vector<ArcPoint> arc;
        for (int i = 0; i <= n; ++i) {
            const double c = static_cast<double>(i) * h;
            if (c < a) {
                const double s = std::sqrt(a * a - c * c);
                arc.push_back({std::atan2(s, c), {c, s}, true});
                arc.push_back({std::atan2(c, s), {s, c}, true});
            }
        }
        const int equal = n * n / 2;
        const double step = std::acos(-1.0) / 2 / equal;
        for (int k = 1; k < equal; ++k) {
            const double t = k * step;
            bool near_crossing = false;
            for (const auto& q : arc) {
                near_crossing |= q.crossing && std::abs(q.theta - t) < 0.25 * step;
            }
            if (!near_crossing) {
                arc.push_back({t, {a * std::cos(t), a * std::sin(t)}, false});
            }
        }
        std::sort(
            arc.begin(), arc.end(), [](const auto& l, const auto& r) { return l.theta < r.theta; });
        const auto inside = [&](const std::array<double, 2>& p) {
            const double r = std::hypot(p[0], p[1]);
            require(std::abs(r - a) > 1e-9, "grid corner on the hole circle");
            return r < a;
        };
        const auto crossing_index = [&](const std::array<double, 2>& p) {
            for (std::size_t k = 0; k < arc.size(); ++k) {
                if (arc[k].crossing && arc[k].p == p) {
                    return k;
                }
            }
            throw std::runtime_error("missing circle/grid crossing");
        };
        std::vector<PrismK2Element> elements;
        std::vector<std::vector<std::size_t>> maps;
        std::vector<std::vector<double>> loads;
        std::map<std::vector<double>, std::size_t> ids;
        std::vector<std::vector<K2Point>> node_points; // point or face corners
        std::vector<double> node_value;
        double min_eta = 1;
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                const double x0 = static_cast<double>(i) * h, x1 = static_cast<double>(i + 1) * h;
                const double y0 = static_cast<double>(j) * h, y1 = static_cast<double>(j + 1) * h;
                const std::array<std::array<double, 2>, 4> c{
                    {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}};
                std::array<bool, 4> in{};
                int count = 0;
                for (int k = 0; k < 4; ++k) {
                    in[k] = inside(c[k]);
                    count += in[k];
                }
                if (count == 4) {
                    continue;
                }
                std::vector<std::array<double, 2>> ring;
                int start = 0;
                while (in[start]) {
                    ++start;
                }
                std::size_t entry = 0;
                for (int s = 0; s < 4; ++s) {
                    const int k = (start + s) % 4, l = (k + 1) % 4;
                    if (!in[k]) {
                        ring.push_back(c[k]);
                    }
                    if (in[k] != in[l]) {
                        std::array<double, 2> x{};
                        if (c[k][1] == c[l][1]) {
                            x = {std::sqrt(a * a - c[k][1] * c[k][1]), c[k][1]};
                        } else {
                            x = {c[k][0], std::sqrt(a * a - c[k][0] * c[k][0])};
                        }
                        const auto index = crossing_index(x);
                        if (!in[k]) {
                            entry = index;
                            ring.push_back(x);
                        } else {
                            require(index < entry, "hole arc must run clockwise in a cut cell");
                            for (std::size_t q = entry - 1; q > index; --q) {
                                ring.push_back(arc[q].p);
                            }
                            ring.push_back(x);
                        }
                    }
                }
                double area = 0;
                for (std::size_t k = 0; k < ring.size(); ++k) {
                    const auto& p = ring[k];
                    const auto& q = ring[(k + 1) % ring.size()];
                    area += 0.5 * (p[0] * q[1] - q[0] * p[1]);
                }
                const double eta = area / (h * h);
                min_eta = std::min(min_eta, eta);
                require(eta >= kKirschMinimumEta, "Kirsch k=2 prism eta below the 0.01 floor");
                PrismK2Input cell{ring, 0, h, kKirschYoung, kKirschPoisson};
                auto e = take(prism_element_k2(cell));
                const auto values = samples(e, exact);
                const std::size_t nv = ring.size();
                std::vector<std::size_t> map(e.boundary_dofs);
                const auto bind =
                    [&](std::size_t a_local, std::vector<double> key, std::vector<K2Point> where) {
                        for (auto& v : key) {
                            v = v == 0.0 ? 0.0 : v;
                        }
                        auto [it, added] = ids.emplace(std::move(key), ids.size());
                        if (added) {
                            node_points.push_back(std::move(where));
                            node_value.insert(node_value.end(),
                                              values.begin() + 3 * a_local,
                                              values.begin() + 3 * a_local + 3);
                        }
                        map[a_local] = it->second;
                    };
                for (std::size_t q = 0; q < 5 * nv; ++q) {
                    const auto& p = e.dof_points[q];
                    bind(q, {0, p[0], p[1], p[2]}, {p});
                }
                for (const auto& face : e.faces) {
                    auto corners = face.corners;
                    std::sort(corners.begin(), corners.end());
                    std::vector<double> key{1};
                    for (const auto& p : corners) {
                        key.insert(key.end(), p.begin(), p.end());
                    }
                    bind(face.dofs.back(), std::move(key), face.corners);
                }
                loads.emplace_back(3 * (e.boundary_dofs + 1), 0.0);
                maps.push_back(std::move(map));
                elements.push_back(std::move(e));
            }
        }
        const std::size_t nodes = node_points.size();
        require(3 * nodes < kKirschDofBudget, "Kirsch k=2 DOF budget");
        std::vector<long long> free_id(3 * nodes, -1);
        std::vector<double> fixed_value = node_value;
        std::size_t free_count = 0;
        for (std::size_t q = 0; q < nodes; ++q) {
            const auto all = [&](std::size_t axis, double v) {
                return std::all_of(node_points[q].begin(),
                                   node_points[q].end(),
                                   [&](const K2Point& p) { return p[axis] == v; });
            };
            const bool outer = all(0, 1.0) || all(1, 1.0);
            const std::array<bool, 3> fixed{outer || all(0, 0.0), outer || all(1, 0.0), true};
            for (std::size_t d = 0; d < 3; ++d) {
                if (!fixed[d]) {
                    free_id[3 * q + d] = static_cast<long long>(free_count++);
                } else if (!outer) {
                    fixed_value[3 * q + d] = 0.0; // symmetry planes and u_z
                }
            }
        }
        std::vector<std::map<std::size_t, double>> rows(free_count);
        std::vector<double> rhs(free_count, 0.0);
        for (std::size_t c = 0; c < elements.size(); ++c) {
            const auto& e = elements[c];
            const auto condensed = take(prism_k2_condense_load(e, loads[c]));
            const std::size_t local = 3 * e.boundary_dofs;
            for (std::size_t i = 0; i < local; ++i) {
                const auto gi = free_id[3 * maps[c][i / 3] + i % 3];
                if (gi < 0) {
                    continue;
                }
                rhs[static_cast<std::size_t>(gi)] += condensed[i];
                for (std::size_t j = 0; j < local; ++j) {
                    const auto global = 3 * maps[c][j / 3] + j % 3;
                    const auto gj = free_id[global];
                    const double k = e.condensed_stiffness(i, j);
                    if (gj < 0) {
                        rhs[static_cast<std::size_t>(gi)] -= k * fixed_value[global];
                    } else {
                        rows[static_cast<std::size_t>(gi)][static_cast<std::size_t>(gj)] += k;
                    }
                }
            }
        }
        std::vector<std::size_t> offset{0}, column;
        std::vector<double> entry_value, diagonal(free_count, 0.0);
        for (std::size_t i = 0; i < free_count; ++i) {
            for (auto [j, v] : rows[i]) {
                column.push_back(j);
                entry_value.push_back(v);
                if (j == i) {
                    diagonal[i] = v;
                }
            }
            offset.push_back(column.size());
            require(diagonal[i] > 0 && std::isfinite(diagonal[i]), "positive Kirsch diagonal");
        }
        rows.clear();
        const auto apply = [&](const std::vector<double>& x) {
            std::vector<double> y(free_count, 0.0);
            for (std::size_t i = 0; i < free_count; ++i) {
                for (std::size_t k = offset[i]; k < offset[i + 1]; ++k) {
                    y[i] += entry_value[k] * x[column[k]];
                }
            }
            return y;
        };
        const double rhs_norm = std::sqrt(inner(rhs, rhs));
        require(rhs_norm > 0 && std::isfinite(rhs_norm), "nonzero Kirsch load");
        std::vector<double> x(free_count, 0.0), r = rhs, z(free_count), p(free_count);
        for (std::size_t i = 0; i < free_count; ++i) {
            z[i] = r[i] / diagonal[i];
        }
        p = z;
        double rz = inner(r, z);
        int iterations = 0;
        for (; iterations < 500000; ++iterations) {
            if (std::sqrt(inner(r, r)) <= kHoleSolveTolerance * rhs_norm) {
                break;
            }
            const auto ap = apply(p);
            const double alpha = rz / inner(p, ap);
            require(std::isfinite(alpha) && alpha > 0, "Kirsch PCG breakdown");
            for (std::size_t i = 0; i < free_count; ++i) {
                x[i] += alpha * p[i];
                r[i] -= alpha * ap[i];
                z[i] = r[i] / diagonal[i];
            }
            const double next = inner(r, z);
            const double beta = next / rz;
            rz = next;
            for (std::size_t i = 0; i < free_count; ++i) {
                p[i] = z[i] + beta * p[i];
            }
        }
        auto residual = apply(x);
        for (std::size_t i = 0; i < free_count; ++i) {
            residual[i] -= rhs[i];
        }
        const double true_residual = std::sqrt(inner(residual, residual));
        require(std::isfinite(true_residual) && true_residual <= kK2TrueResidualDoor * rhs_norm,
                "Kirsch true residual failed R5 door");
        std::vector<double> solution = fixed_value;
        for (std::size_t q = 0; q < 3 * nodes; ++q) {
            if (free_id[q] >= 0) {
                solution[q] = x[static_cast<std::size_t>(free_id[q])];
            }
        }
        double u_error = 0, s_error = 0, u_norm = 0, s_norm = 0;
        for (std::size_t c = 0; c < elements.size(); ++c) {
            const auto& e = elements[c];
            std::vector<double> u(3 * (e.boundary_dofs + 1));
            for (std::size_t q = 0; q < e.boundary_dofs; ++q) {
                for (std::size_t d = 0; d < 3; ++d) {
                    u[3 * q + d] = solution[3 * maps[c][q] + d];
                }
            }
            const auto mean = take(prism_k2_recover_mean(
                e, std::span<const double>(u).first(3 * e.boundary_dofs), loads[c]));
            for (std::size_t d = 0; d < 3; ++d) {
                u[3 * e.boundary_dofs + d] = mean[d];
            }
            integrate_cell(e, [&](const K2Point& point, double w) {
                const auto sigma = kirsch_sigma(point);
                const auto recovered =
                    stress(projected_gradient(e, u, point), kKirschYoung, kKirschPoisson);
                const auto ue = kirsch_u(point);
                const auto du = plus(projected_value(e, u, point), ue, -1);
                u_error += w * dot(du, du);
                u_norm += w * dot(ue, ue);
                for (std::size_t i = 0; i < 3; ++i) {
                    for (std::size_t j = 0; j < 3; ++j) {
                        const double error = recovered[i][j] - sigma[i][j];
                        s_error += w * error * error;
                        s_norm += w * sigma[i][j] * sigma[i][j];
                    }
                }
            });
        }
        const double eu = std::sqrt(u_error / u_norm), es = std::sqrt(s_error / s_norm);
        require(std::isfinite(eu) && std::isfinite(es) && eu > kMinimumRateError &&
                    es > kMinimumRateError,
                "missing, nonfinite, or roundoff-only Kirsch error");
        std::cout << "kirsch k=2 n=" << n << " cells=" << elements.size() << " min_eta=" << min_eta
                  << " full_dofs=" << 3 * nodes << " free_dofs=" << free_count
                  << " pcg_iterations=" << iterations
                  << " true_relative_residual=" << true_residual / rhs_norm << " e_u=" << eu
                  << " e_stress=" << es;
        if (n > 8) {
            require(eu < previous_u && es < previous_s, "Kirsch errors must strictly decrease");
            const double pu = std::log(previous_u / eu) / std::log(2.0);
            const double ps = std::log(previous_s / es) / std::log(2.0);
            std::cout << " p_u=" << pu << " p_stress=" << ps;
            require(std::isfinite(pu) && pu >= kMinimumDisplacementOrder,
                    "Kirsch k=2 displacement rate");
            require(std::isfinite(ps) && ps >= kMinimumStressOrder, "Kirsch k=2 stress rate");
        }
        std::cout << std::endl;
        previous_u = eu;
        previous_s = es;
    }
}

void errors() {
    const PrismK2Element missing_element;
    const std::array<double, 3> zero_mean_load{};
    rejected(prism_k2_condense_load(missing_element, zero_mean_load));
    rejected(prism_k2_recover_mean(missing_element, {}, zero_mean_load));
    auto cell = cube();
    cell.z1 = cell.z0;
    rejected(prism_element_k2(cell));
    cell = cube();
    cell.vertices[0][0] = std::numeric_limits<double>::quiet_NaN();
    rejected(prism_element_k2(cell));
    cell = cube();
    std::reverse(cell.vertices.begin(), cell.vertices.end());
    rejected(prism_element_k2(cell));
    cell = cube();
    std::swap(cell.vertices[1], cell.vertices[2]); // Self-intersecting ring.
    rejected(prism_element_k2(cell));
    cell = cube();
    cell.vertices[1] = cell.vertices[0];
    rejected(prism_element_k2(cell));
    cell = cube();
    cell.young = 0;
    rejected(prism_element_k2(cell));
    cell = cube();
    cell.poisson = 0.5;
    rejected(prism_element_k2(cell));
    const std::array<K2Point, 4> nonplanar{{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 1}}};
    rejected(q2_moment_trace(nonplanar));
    const auto element = take(prism_element_k2(cube()));
    rejected(prism_k2_body_load(element, {}));
    rejected(prism_k2_body_load(element, [](const K2Point&) {
        return K2Point{std::numeric_limits<double>::infinity(), 0, 0};
    }));
    rejected(prism_k2_face_load(element, element.faces.size(), quadratic));
    rejected(prism_k2_condense_load(element, {}));
    rejected(prism_k2_recover_mean(element, {}, {}));
    const std::array<SharedQ2K2Face, 1> shared{{{0, 3, 0}}};
    auto prism = left_cube();
    auto hex = empty_hex_patch();
    prism.full_load.clear();
    rejected(assemble_prism_k2_patch(std::span(&prism, 1), hex, shared));
    prism = left_cube();
    hex.faces[0][0] = hex.nodes.size();
    rejected(assemble_prism_k2_patch(std::span(&prism, 1), hex, shared));
    hex = empty_hex_patch();
    hex.nodes[12][0] += kGeometryMismatch;
    rejected(assemble_prism_k2_patch(std::span(&prism, 1), hex, shared));
    hex = empty_hex_patch();
    const std::array<SharedQ2K2Face, 2> duplicate{{{0, 3, 0}, {0, 3, 0}}};
    rejected(assemble_prism_k2_patch(std::span(&prism, 1), hex, duplicate));
    hex = empty_hex_patch();
    hex.load.clear();
    rejected(assemble_prism_k2_patch(std::span(&prism, 1), hex, shared));
}
} // namespace
int main(int argc, char** argv) {
    try {
        chipcae::solve::detail::KokkosSession kokkos;
        require(argc == 2, "one test mode required");
        const std::string mode = argv[1];
        if (mode == "patch") {
            patch();
        } else if (mode == "trace") {
            trace();
        } else if (mode == "traction") {
            two_sided();
        } else if (mode == "hole_rate") {
            rate();
        } else if (mode == "kirsch") {
            kirsch();
        } else if (mode == "hole_solve") {
            hole_solve();
        } else if (mode == "solve") {
            solve_cases();
        } else if (mode == "errors") {
            errors();
        } else {
            throw std::runtime_error("unknown test mode");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
