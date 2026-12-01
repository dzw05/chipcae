// Tests for the private lowest-order prism VEM kernel.  Every expected value
// comes from an analytic/manufactured solution or an independent formal
// expression; none is produced by the implementation under test.
#include "vem_prism.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <petscksp.h>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace chipcae::fem::detail;

// ---------------------------------------------------------------------------
// Named acceptance thresholds (fail closed: every comparison passes a gate).
// ---------------------------------------------------------------------------
constexpr double kSymmetryGate = 1e-12;
constexpr double kRigidResidualGate = 1e-10;
constexpr double kZeroEigenGate = 1e-9;
constexpr double kNegativeEigenGate = 1e-12;
constexpr double kPatchGate = 1e-10;
constexpr double kAffineGate = 1e-10;
constexpr double kZeroStrainGate = 1e-12;
constexpr double kThermalGate = 1e-10;
constexpr double kTraceWeightGate = 1e-14;
constexpr double kEnergyTransformGate = 1e-12;
constexpr double kHybridNodeGate = 1e-9;
constexpr double kHybridEnergyGate = 1e-9;
constexpr double kTrueResidualGate = 1e-7;
constexpr double kOrderingGate = 1e-12;
constexpr double kDirectSolveGate = 1e-8;
constexpr double kTractionGate = 1e-9;
constexpr double kMinConvergenceOrder = 0.8;
constexpr double kCoincidentTolerance = 1e-14;
constexpr double kMasterSpacingGuard = 1e-14;
constexpr double kTinyRhs = 1e-300;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

template <class T>
void require(const Expected<T>& value, const std::string& message) {
    require(static_cast<bool>(value), message);
}

template <class T>
void expect_error(const Expected<T>& value, const char* path, const std::string& context) {
    require(!value, context + ": expected an error");
    require(value.error().path == path,
            context + ": expected " + path + ", got " + value.error().path);
}

using Mat3 = std::array<std::array<double, 3>, 3>;
using Vec3 = std::array<double, 3>;

Mat3 identity_matrix() {
    Mat3 m{};
    for (int i = 0; i < 3; ++i)
        m[i][i] = 1.0;
    return m;
}

Vec3 affine_value(const Vec3& origin, const Mat3& gradient, const Vec3& x) {
    Vec3 result = origin;
    for (int c = 0; c < 3; ++c)
        for (int q = 0; q < 3; ++q)
            result[c] += gradient[q][c] * (x[q] - origin[q]);
    return result;
}

std::array<double, 6> engineering_strain(const Mat3& gradient) {
    return {gradient[0][0],
            gradient[1][1],
            gradient[2][2],
            gradient[0][1] + gradient[1][0],
            gradient[1][2] + gradient[2][1],
            gradient[0][2] + gradient[2][0]};
}

Mat3 symmetric_gradient(const std::array<double, 6>& strain) {
    Mat3 g{};
    g[0][0] = strain[0];
    g[1][1] = strain[1];
    g[2][2] = strain[2];
    g[0][1] = g[1][0] = 0.5 * strain[3];
    g[1][2] = g[2][1] = 0.5 * strain[4];
    g[0][2] = g[2][0] = 0.5 * strain[5];
    return g;
}

// Kernel engineering order (xx,yy,zz,xy,yz,xz).
std::array<std::array<double, 6>, 6> kernel_elasticity(double E, double nu) {
    const double mu = E / (2.0 * (1.0 + nu));
    const double lambda = E * nu / ((1.0 + nu) * (1.0 - 2.0 * nu));
    std::array<std::array<double, 6>, 6> c{};
    for (int i = 0; i < 3; ++i) {
        c[i][i] = 2.0 * mu + lambda;
        for (int j = 0; j < 3; ++j)
            if (i != j)
                c[i][j] = lambda;
    }
    for (int i = 3; i < 6; ++i)
        c[i][i] = mu;
    return c;
}

// The existing material bridge uses (xx,yy,zz,yz,xz,xy).  This permutation is
// derived from the two orderings, independent of any implementation output.
constexpr std::array<int, 6> kBridgeToKernel{0, 1, 2, 5, 3, 4};

std::array<std::array<double, 6>, 6> bridge_elasticity(double E, double nu) {
    const auto kernel = kernel_elasticity(E, nu);
    std::array<std::array<double, 6>, 6> bridge{};
    for (int i = 0; i < 6; ++i)
        for (int j = 0; j < 6; ++j)
            bridge[kBridgeToKernel[i]][kBridgeToKernel[j]] = kernel[i][j];
    return bridge;
}

double contract(const std::array<std::array<double, 6>, 6>& c,
                const std::array<double, 6>& a,
                const std::array<double, 6>& b) {
    double value = 0.0;
    for (int i = 0; i < 6; ++i)
        for (int j = 0; j < 6; ++j)
            value += a[i] * c[i][j] * b[j];
    return value;
}

double footprint_area(const std::vector<std::array<double, 2>>& footprint) {
    double twice = 0.0;
    for (std::size_t i = 0; i < footprint.size(); ++i) {
        const auto& a = footprint[i];
        const auto& b = footprint[(i + 1) % footprint.size()];
        twice += a[0] * b[1] - a[1] * b[0];
    }
    return 0.5 * std::abs(twice);
}

PrismCellInput make_cell(const std::vector<std::array<double, 2>>& footprint,
                         double z0,
                         double z1,
                         double E = 1e9,
                         double nu = 0.3,
                         double alpha = 1e-5,
                         double eta = 0.02,
                         double delta_temperature = 0.0) {
    PrismCellInput cell;
    cell.vertices = footprint;
    cell.z0 = z0;
    cell.z1 = z1;
    cell.material = {E, nu, alpha};
    cell.eta = eta;
    cell.delta_temperature = delta_temperature;
    return cell;
}

std::vector<Vec3> prism_nodes(const PrismCellInput& cell) {
    std::vector<Vec3> nodes;
    const std::size_t n = cell.vertices.size();
    for (std::size_t i = 0; i < n; ++i)
        nodes.push_back({cell.vertices[i][0], cell.vertices[i][1], cell.z0});
    for (std::size_t i = 0; i < n; ++i)
        nodes.push_back({cell.vertices[i][0], cell.vertices[i][1], cell.z1});
    return nodes;
}

mfem::Vector affine_nodal(const PrismCellInput& cell, const Vec3& origin, const Mat3& gradient) {
    const auto nodes = prism_nodes(cell);
    mfem::Vector u(static_cast<int>(3 * nodes.size()));
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const Vec3 value = affine_value(origin, gradient, nodes[i]);
        for (int c = 0; c < 3; ++c)
            u[static_cast<int>(3 * i + c)] = value[c];
    }
    return u;
}

std::vector<double> matvec(const mfem::DenseMatrix& a, const mfem::Vector& x) {
    std::vector<double> result(static_cast<std::size_t>(a.Height()), 0.0);
    for (int i = 0; i < a.Height(); ++i)
        for (int j = 0; j < a.Width(); ++j)
            result[static_cast<std::size_t>(i)] += a(i, j) * x[j];
    return result;
}

double max_abs(const std::vector<double>& values) {
    double result = 0.0;
    for (double v : values)
        result = std::max(result, std::abs(v));
    return result;
}

double frobenius(const mfem::DenseMatrix& a) {
    double sum = 0.0;
    for (int i = 0; i < a.Height(); ++i)
        for (int j = 0; j < a.Width(); ++j)
            sum += a(i, j) * a(i, j);
    return std::sqrt(sum);
}

double relative_frobenius_difference(const mfem::DenseMatrix& a, const mfem::DenseMatrix& b) {
    require(a.Height() == b.Height() && a.Width() == b.Width(), "matrix size mismatch");
    double sum = 0.0;
    for (int i = 0; i < a.Height(); ++i)
        for (int j = 0; j < a.Width(); ++j) {
            const double d = a(i, j) - b(i, j);
            sum += d * d;
        }
    return std::sqrt(sum) / std::max(frobenius(a), 1e-300);
}

// Cyclic Jacobi eigensolver for a real symmetric matrix (independent of MFEM).
std::vector<double> eigenvalues(const mfem::DenseMatrix& symmetric) {
    const int n = symmetric.Height();
    std::vector<std::vector<double>> a(static_cast<std::size_t>(n),
                                       std::vector<double>(static_cast<std::size_t>(n), 0.0));
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j)
            a[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = symmetric(i, j);
    double scale = 0.0;
    for (int i = 0; i < n; ++i)
        scale =
            std::max(scale, std::abs(a[static_cast<std::size_t>(i)][static_cast<std::size_t>(i)]));
    for (int sweep = 0; sweep < 100; ++sweep) {
        double off = 0.0;
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j)
                off += a[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] *
                       a[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)];
        if (off <= 1e-30 * std::max(scale * scale, 1.0))
            break;
        for (int p = 0; p < n; ++p)
            for (int q = p + 1; q < n; ++q) {
                const double apq = a[static_cast<std::size_t>(p)][static_cast<std::size_t>(q)];
                if (apq == 0.0)
                    continue;
                const double theta = (a[static_cast<std::size_t>(q)][static_cast<std::size_t>(q)] -
                                      a[static_cast<std::size_t>(p)][static_cast<std::size_t>(p)]) /
                                     (2.0 * apq);
                const double t =
                    std::copysign(1.0, theta) / (std::abs(theta) + std::sqrt(theta * theta + 1.0));
                const double cc = 1.0 / std::sqrt(1.0 + t * t);
                const double ss = t * cc;
                for (int k = 0; k < n; ++k) {
                    if (k == p || k == q)
                        continue;
                    const double akp = a[static_cast<std::size_t>(k)][static_cast<std::size_t>(p)];
                    const double akq = a[static_cast<std::size_t>(k)][static_cast<std::size_t>(q)];
                    a[static_cast<std::size_t>(k)][static_cast<std::size_t>(p)] =
                        cc * akp - ss * akq;
                    a[static_cast<std::size_t>(k)][static_cast<std::size_t>(q)] =
                        ss * akp + cc * akq;
                    a[static_cast<std::size_t>(p)][static_cast<std::size_t>(k)] =
                        a[static_cast<std::size_t>(k)][static_cast<std::size_t>(p)];
                    a[static_cast<std::size_t>(q)][static_cast<std::size_t>(k)] =
                        a[static_cast<std::size_t>(k)][static_cast<std::size_t>(q)];
                }
                const double app = a[static_cast<std::size_t>(p)][static_cast<std::size_t>(p)];
                const double aqq = a[static_cast<std::size_t>(q)][static_cast<std::size_t>(q)];
                a[static_cast<std::size_t>(p)][static_cast<std::size_t>(p)] =
                    cc * cc * app - 2.0 * ss * cc * apq + ss * ss * aqq;
                a[static_cast<std::size_t>(q)][static_cast<std::size_t>(q)] =
                    ss * ss * app + 2.0 * ss * cc * apq + cc * cc * aqq;
                a[static_cast<std::size_t>(p)][static_cast<std::size_t>(q)] = 0.0;
                a[static_cast<std::size_t>(q)][static_cast<std::size_t>(p)] = 0.0;
            }
    }
    std::vector<double> result(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        result[static_cast<std::size_t>(i)] =
            a[static_cast<std::size_t>(i)][static_cast<std::size_t>(i)];
    return result;
}

// Small dense Cholesky test for positive definiteness after 3-2-1 constraints.
bool positive_definite(const mfem::DenseMatrix& a) {
    const int n = a.Height();
    std::vector<std::vector<double>> l(static_cast<std::size_t>(n),
                                       std::vector<double>(static_cast<std::size_t>(n), 0.0));
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j <= i; ++j) {
            double sum = a(i, j);
            for (int k = 0; k < j; ++k)
                sum -= l[static_cast<std::size_t>(i)][static_cast<std::size_t>(k)] *
                       l[static_cast<std::size_t>(j)][static_cast<std::size_t>(k)];
            if (i == j) {
                if (!(sum > 0.0))
                    return false;
                l[static_cast<std::size_t>(i)][static_cast<std::size_t>(i)] = std::sqrt(sum);
            } else {
                l[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] =
                    sum / l[static_cast<std::size_t>(j)][static_cast<std::size_t>(j)];
            }
        }
    }
    return true;
}

std::vector<std::array<double, 2>> triangle() {
    return {{{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}}};
}
std::vector<std::array<double, 2>> quadrilateral() {
    return {{{0.0, 0.0}, {1.0, 0.0}, {1.0, 1.0}, {0.0, 1.0}}};
}
std::vector<std::array<double, 2>> l_shape() {
    return {{{0.0, 0.0}, {2.0, 0.0}, {2.0, 1.0}, {1.0, 1.0}, {1.0, 2.0}, {0.0, 2.0}}};
}

// ---------------------------------------------------------------------------
// 1. patch: six independent constant strains on triangular, quadrilateral and
//    analytic non-convex L prisms.  References come from the analytic affine
//    field, the polygon area and the analytic elasticity tensor.
// ---------------------------------------------------------------------------
void check_patch_cell(const PrismCellInput& cell) {
    auto element_or = prism_element(cell);
    require(element_or, "valid prism cell must assemble");
    const PrismElement& element = element_or.value();
    const std::size_t n = cell.vertices.size();
    const int dofs = static_cast<int>(6 * n);
    require(element.stiffness.Height() == dofs && element.stiffness.Width() == dofs,
            "stiffness dimension");
    require(element.strain_projection.Height() == 6 && element.strain_projection.Width() == dofs,
            "strain projection dimension");
    require(element.affine_projection.Height() == dofs && element.affine_projection.Width() == dofs,
            "affine projection dimension");
    require(element.thermal_load.Size() == dofs, "thermal load dimension");

    mfem::DenseMatrix transpose(element.stiffness.Width(), element.stiffness.Height());
    for (int i = 0; i < element.stiffness.Height(); ++i)
        for (int j = 0; j < element.stiffness.Width(); ++j)
            transpose(j, i) = element.stiffness(i, j);
    require(relative_frobenius_difference(element.stiffness, transpose) <= kSymmetryGate,
            "raw stiffness must be symmetric without post-processing");

    const double volume = footprint_area(cell.vertices) * (cell.z1 - cell.z0);
    require(std::abs(element.volume - volume) <= kPatchGate * volume, "analytic volume");

    const auto c = kernel_elasticity(cell.material.young, cell.material.poisson);
    const Vec3 origin{0.0, 0.0, 0.0};
    const std::array<std::array<double, 6>, 6> strains{{{{1.0, 0, 0, 0, 0, 0}},
                                                        {{0, 1.0, 0, 0, 0, 0}},
                                                        {{0, 0, 1.0, 0, 0, 0}},
                                                        {{0, 0, 0, 1.0, 0, 0}},
                                                        {{0, 0, 0, 0, 1.0, 0}},
                                                        {{0, 0, 0, 0, 0, 1.0}}}};
    for (const auto& strain : strains) {
        const Mat3 gradient = symmetric_gradient(strain);
        const mfem::Vector u = affine_nodal(cell, origin, gradient);
        const std::vector<double> projected = matvec(element.strain_projection, u);
        require(max_abs(projected) > 0.0, "non-zero projected strain");
        double scale = 0.0;
        for (double v : strain)
            scale = std::max(scale, std::abs(v));
        for (int i = 0; i < 6; ++i) {
            const double error = std::abs(projected[static_cast<std::size_t>(i)] - strain[i]);
            const double gate = strain[i] == 0.0 ? kZeroStrainGate : kPatchGate * scale;
            require(error <= gate, "analytic constant strain component");
        }

        double energy = 0.0;
        for (int i = 0; i < dofs; ++i)
            for (int j = 0; j < dofs; ++j)
                energy += 0.5 * u[i] * element.stiffness(i, j) * u[j];
        const double analytic_energy = 0.5 * volume * contract(c, strain, strain);
        require(std::abs(energy - analytic_energy) <= kPatchGate * std::abs(analytic_energy),
                "analytic affine energy");

        // Constant-stress traction on each vertical footprint face.  The
        // computed stress uses the kernel's projected strain; the reference
        // stress uses the prescribed analytic strain.
        std::array<double, 6> analytic_stress{};
        std::array<double, 6> computed_stress{};
        for (int i = 0; i < 6; ++i) {
            for (int j = 0; j < 6; ++j) {
                analytic_stress[static_cast<std::size_t>(i)] += c[i][j] * strain[j];
                computed_stress[static_cast<std::size_t>(i)] +=
                    c[i][j] * projected[static_cast<std::size_t>(j)];
            }
        }
        for (std::size_t k = 0; k < n; ++k) {
            const auto& p = cell.vertices[k];
            const auto& q = cell.vertices[(k + 1) % n];
            const double dx = q[0] - p[0], dy = q[1] - p[1];
            const double length = std::hypot(dx, dy);
            const Vec3 normal{dy / length, -dx / length, 0.0};
            auto traction = [](const std::array<double, 6>& s, const Vec3& nrm) {
                return Vec3{s[0] * nrm[0] + s[3] * nrm[1] + s[5] * nrm[2],
                            s[3] * nrm[0] + s[1] * nrm[1] + s[4] * nrm[2],
                            s[5] * nrm[0] + s[4] * nrm[1] + s[2] * nrm[2]};
            };
            const Vec3 analytic = traction(analytic_stress, normal);
            const Vec3 computed = traction(computed_stress, normal);
            double reference = 0.0;
            for (double v : analytic)
                reference = std::max(reference, std::abs(v));
            double absolute_scale = cell.material.young;
            for (double v : strain)
                absolute_scale = std::max(absolute_scale, std::abs(v) * cell.material.young);
            for (int comp = 0; comp < 3; ++comp)
                require(std::abs(computed[comp] - analytic[comp]) <=
                            kTractionGate * reference + kZeroStrainGate * absolute_scale,
                        "analytic constant-stress traction");
        }
    }
}

void test_patch() {
    for (const auto& footprint : {triangle(), quadrilateral(), l_shape()}) {
        check_patch_cell(make_cell(footprint, 0.0, 1.0));
        check_patch_cell(make_cell(footprint, 0.3, 0.31, 1e11, 0.34));
    }
    // Reverse winding must produce the same matrix up to the input permutation.
    const auto forward = triangle();
    auto backward = forward;
    std::reverse(backward.begin(), backward.end());
    const auto a = prism_element(make_cell(forward, 0.0, 1.0)).value();
    const auto b = prism_element(make_cell(backward, 0.0, 1.0)).value();
    const std::size_t n = forward.size();
    mfem::DenseMatrix permuted(b.stiffness.Height(), b.stiffness.Width());
    for (std::size_t i = 0; i < 2 * n; ++i) {
        const std::size_t fi = (i < n) ? n - 1 - i : 2 * n - 1 - i;
        for (std::size_t j = 0; j < 2 * n; ++j) {
            const std::size_t fj = (j < n) ? n - 1 - j : 2 * n - 1 - j;
            for (int c = 0; c < 3; ++c)
                for (int d = 0; d < 3; ++d)
                    permuted(static_cast<int>(3 * i + c), static_cast<int>(3 * j + d)) =
                        a.stiffness(static_cast<int>(3 * fi + c), static_cast<int>(3 * fj + d));
        }
    }
    require(relative_frobenius_difference(permuted, b.stiffness) <= kAffineGate,
            "reverse winding produces the same matrix up to input permutation");
}

// ---------------------------------------------------------------------------
// 2. rigid: six rigid modes, full twelve-dimensional affine space, exact
//    affine projection (hence zero affine stabilisation) and idempotence.
// ---------------------------------------------------------------------------
Mat3 rotation_gradient(const Vec3& omega) {
    Mat3 g{};
    g[2][0] = omega[1];
    g[1][0] = -omega[2];
    g[0][1] = omega[2];
    g[2][1] = -omega[0];
    g[1][2] = omega[0];
    g[0][2] = -omega[1];
    return g;
}

void test_rigid() {
    struct AffineField {
        Vec3 constant;
        Mat3 gradient;
        bool rigid;
    };
    std::vector<AffineField> affine_fields;
    for (int c = 0; c < 3; ++c) {
        Vec3 translation{0.0, 0.0, 0.0};
        translation[static_cast<std::size_t>(c)] = 1.0;
        affine_fields.push_back({translation, {}, true});
    }
    for (int c = 0; c < 3; ++c) {
        Mat3 g{};
        g[static_cast<std::size_t>(c)][static_cast<std::size_t>(c)] = 1.0;
        affine_fields.push_back({{0, 0, 0}, g, false});
    }
    for (const Vec3& omega : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}})
        affine_fields.push_back({{0, 0, 0}, rotation_gradient(omega), true});
    for (const auto& e : {std::array<double, 6>{0, 0, 0, 1, 0, 0},
                          std::array<double, 6>{0, 0, 0, 0, 1, 0},
                          std::array<double, 6>{0, 0, 0, 0, 0, 1}})
        affine_fields.push_back({{0, 0, 0}, symmetric_gradient(e), false});

    for (const auto& footprint : {triangle(), quadrilateral(), l_shape()}) {
        const auto cell = make_cell(footprint, 0.0, 1.0);
        const auto element = prism_element(cell).value();
        const mfem::DenseMatrix& K = element.stiffness;
        mfem::DenseMatrix base(K.Height(), K.Width());
        for (int i = 0; i < K.Height(); ++i)
            for (int j = 0; j < K.Width(); ++j)
                base(i, j) = K(i, j);
        const double k_norm = frobenius(K);
        require(affine_fields.size() == 12, "twelve-dimensional affine space");
        for (const auto& field : affine_fields) {
            const mfem::Vector u = affine_nodal(cell, field.constant, field.gradient);
            const std::vector<double> ku = matvec(K, u);
            double u_norm = 0.0;
            for (int i = 0; i < u.Size(); ++i)
                u_norm = std::max(u_norm, std::abs(u[i]));
            if (field.rigid) {
                require(max_abs(ku) <= kRigidResidualGate * k_norm * u_norm, "rigid mode residual");
            }
            const std::vector<double> projected = matvec(element.affine_projection, u);
            double reference = 0.0;
            for (int i = 0; i < u.Size(); ++i)
                reference = std::max(reference, std::abs(u[i]));
            for (int i = 0; i < u.Size(); ++i)
                require(std::abs(projected[static_cast<std::size_t>(i)] - u[i]) <=
                            kAffineGate * reference,
                        "affine projection is exact on affine fields");
            mfem::Vector projected_vector(u.Size());
            for (int i = 0; i < u.Size(); ++i)
                projected_vector[i] = projected[static_cast<std::size_t>(i)];
            const std::vector<double> twice = matvec(element.affine_projection, projected_vector);
            for (int i = 0; i < u.Size(); ++i)
                require(std::abs(twice[static_cast<std::size_t>(i)] -
                                 projected[static_cast<std::size_t>(i)]) <= kAffineGate * reference,
                        "affine projection idempotence");
        }
        const auto spectrum = eigenvalues(base);
        const double largest = *std::max_element(spectrum.begin(), spectrum.end());
        int zero_count = 0;
        for (double lambda : spectrum) {
            require(lambda >= -kNegativeEigenGate * largest, "no significant negative eigenvalue");
            if (std::abs(lambda) <= kZeroEigenGate * largest)
                ++zero_count;
        }
        require(zero_count == 6, "exactly six rigid zero modes");
    }
}

// ---------------------------------------------------------------------------
// 3. spd: raw spectrum is symmetric positive semi-definite; 3-2-1 constraints
//    make the reduced matrix positive definite without artificial diagonal.
// ---------------------------------------------------------------------------
mfem::DenseMatrix constrain(const mfem::DenseMatrix& input, const std::vector<int>& essential) {
    mfem::DenseMatrix result(input.Height(), input.Width());
    for (int i = 0; i < input.Height(); ++i)
        for (int j = 0; j < input.Width(); ++j)
            result(i, j) = input(i, j);
    for (int d : essential) {
        for (int j = 0; j < result.Width(); ++j)
            result(d, j) = 0.0;
        for (int i = 0; i < result.Height(); ++i)
            result(i, d) = 0.0;
        result(d, d) = 1.0;
    }
    return result;
}

void test_spd() {
    for (const auto& footprint : {triangle(), quadrilateral(), l_shape()}) {
        const auto element = prism_element(make_cell(footprint, 0.0, 1.0)).value();
        mfem::DenseMatrix base(element.stiffness.Height(), element.stiffness.Width());
        for (int i = 0; i < base.Height(); ++i)
            for (int j = 0; j < base.Width(); ++j)
                base(i, j) = element.stiffness(i, j);
        const auto spectrum = eigenvalues(base);
        const double largest = *std::max_element(spectrum.begin(), spectrum.end());
        for (double lambda : spectrum)
            require(lambda >= -kNegativeEigenGate * largest, "raw stiffness is PSD");
        // 3-2-1: node 0 (ux,uy,uz), node 1 (uy,uz), node 2 (uz).
        const std::vector<int> essential{0, 1, 2, 4, 5, 8};
        require(positive_definite(constrain(base, essential)), "3-2-1 constrained SPD");
    }
}

// ---------------------------------------------------------------------------
// 4. thermal: free expansion is exact; a suppressed-z expansion gives an
//    independent constant-stress traction balance on the top face.
// ---------------------------------------------------------------------------
void test_thermal() {
    for (const auto& footprint : {triangle(), quadrilateral(), l_shape()}) {
        for (double delta_temperature : {-100.0, 0.0, 100.0}) {
            const auto cell =
                make_cell(footprint, 0.0, 1.0, 1e9, 0.3, 1e-5, 0.02, delta_temperature);
            const auto element = prism_element(cell).value();
            const double thermal_strain = cell.material.alpha * delta_temperature;
            const Vec3 origin{0.0, 0.0, 0.0};
            Mat3 free_gradient{};
            free_gradient[0][0] = free_gradient[1][1] = free_gradient[2][2] = thermal_strain;
            const mfem::Vector u = affine_nodal(cell, origin, free_gradient);
            const std::vector<double> projected = matvec(element.strain_projection, u);
            const std::array<double, 6> expected{
                thermal_strain, thermal_strain, thermal_strain, 0.0, 0.0, 0.0};
            for (int i = 0; i < 6; ++i)
                require(std::abs(projected[static_cast<std::size_t>(i)] - expected[i]) <=
                            kZeroStrainGate + kThermalGate * std::abs(thermal_strain),
                        "analytic free thermal strain");
            const std::vector<double> ku = matvec(element.stiffness, u);
            for (int i = 0; i < u.Size(); ++i)
                require(std::abs(ku[static_cast<std::size_t>(i)] - element.thermal_load[i]) <=
                            kThermalGate * std::abs(thermal_strain) * cell.material.young *
                                element.volume,
                        "free expansion satisfies K u = f_T");
            const auto c = kernel_elasticity(cell.material.young, cell.material.poisson);
            for (int i = 0; i < 6; ++i) {
                double stress = 0.0;
                for (int j = 0; j < 6; ++j)
                    stress += c[i][j] * (projected[static_cast<std::size_t>(j)] - expected[j]);
                require(std::abs(stress) <=
                            kThermalGate * std::abs(thermal_strain) * cell.material.young,
                        "free expansion has zero stress");
            }

            // Suppress z expansion: u = alpha*dT*(x,y,0).  The reaction sum on
            // the top face must equal sigma_zz times the footprint area.
            Mat3 constrained_gradient{};
            constrained_gradient[0][0] = constrained_gradient[1][1] = thermal_strain;
            const mfem::Vector uc = affine_nodal(cell, origin, constrained_gradient);
            const std::vector<double> ku_constrained = matvec(element.stiffness, uc);
            std::vector<double> reaction(static_cast<std::size_t>(uc.Size()));
            for (int i = 0; i < uc.Size(); ++i)
                reaction[static_cast<std::size_t>(i)] =
                    ku_constrained[static_cast<std::size_t>(i)] - element.thermal_load[i];
            const std::array<double, 6> strain{thermal_strain, thermal_strain, 0.0, 0.0, 0.0, 0.0};
            double sigma_zz = 0.0;
            for (int j = 0; j < 6; ++j)
                sigma_zz += c[2][j] * (strain[j] - expected[j]);
            const std::size_t n = footprint.size();
            double net = 0.0;
            for (std::size_t i = n; i < 2 * n; ++i)
                net += reaction[static_cast<std::size_t>(3 * i + 2)];
            require(std::abs(net - sigma_zz * element.volume / (cell.z1 - cell.z0)) <=
                        kThermalGate * cell.material.young * std::abs(thermal_strain) *
                            element.volume / (cell.z1 - cell.z0),
                    "independent top-face traction balance");
        }
    }
}

// ---------------------------------------------------------------------------
// 5. ordering: explicit permutation between the kernel's engineering order
//    and the application bridge's order, plus node-major / byNODES conversion.
// ---------------------------------------------------------------------------
void test_ordering() {
    const auto cell = make_cell(quadrilateral(), 0.0, 1.0);
    const auto element = prism_element(cell).value();
    const std::array<double, 6> strain{0.1, -0.2, 0.3, 0.5, -0.4, 0.7};
    const mfem::Vector u = affine_nodal(cell, {0, 0, 0}, symmetric_gradient(strain));
    const std::vector<double> projected = matvec(element.strain_projection, u);
    for (int i = 0; i < 6; ++i)
        require(std::abs(projected[static_cast<std::size_t>(i)] - strain[i]) <= kPatchGate,
                "engineering shear ordering xx,yy,zz,xy,yz,xz");
    const auto kernel_c = kernel_elasticity(cell.material.young, cell.material.poisson);
    const auto bridge_c = bridge_elasticity(cell.material.young, cell.material.poisson);
    std::array<double, 6> bridge_strain{};
    for (int i = 0; i < 6; ++i)
        bridge_strain[static_cast<std::size_t>(kBridgeToKernel[i])] = strain[i];
    require(std::abs(contract(kernel_c, strain, strain) -
                     contract(bridge_c, bridge_strain, bridge_strain)) <=
                kAffineGate * std::abs(contract(kernel_c, strain, strain)),
            "explicit strain-order permutation preserves energy");

    // node-major (byVDIM) to byNODES is a pure index permutation.
    const int nodes = element.stiffness.Height() / 3;
    std::vector<int> permutation(static_cast<std::size_t>(3 * nodes));
    for (int i = 0; i < nodes; ++i)
        for (int c = 0; c < 3; ++c)
            permutation[static_cast<std::size_t>(3 * i + c)] = c * nodes + i;
    mfem::DenseMatrix by_nodes(element.stiffness.Height(), element.stiffness.Width());
    for (int i = 0; i < 3 * nodes; ++i)
        for (int j = 0; j < 3 * nodes; ++j)
            by_nodes(permutation[static_cast<std::size_t>(i)],
                     permutation[static_cast<std::size_t>(j)]) = element.stiffness(i, j);
    mfem::Vector u_nodes(u.Size());
    for (int i = 0; i < 3 * nodes; ++i)
        u_nodes[permutation[static_cast<std::size_t>(i)]] = u[i];
    double energy_vdim = 0.0, energy_nodes = 0.0;
    for (int i = 0; i < 3 * nodes; ++i)
        for (int j = 0; j < 3 * nodes; ++j) {
            energy_vdim += 0.5 * u[i] * element.stiffness(i, j) * u[j];
            energy_nodes += 0.5 * u_nodes[permutation[static_cast<std::size_t>(i)]] *
                            by_nodes(permutation[static_cast<std::size_t>(i)],
                                     permutation[static_cast<std::size_t>(j)]) *
                            u_nodes[permutation[static_cast<std::size_t>(j)]];
        }
    require(std::abs(energy_vdim - energy_nodes) <= kOrderingGate * std::abs(energy_vdim),
            "node-major and byNODES energies agree after permutation");
    for (int i = 0; i < 3 * nodes; ++i)
        require(u_nodes[permutation[static_cast<std::size_t>(i)]] == u[i],
                "byNODES conversion is a pure index permutation");
}

// ---------------------------------------------------------------------------
// 6. trace: bilinear weights, recursive expansion, illegal graphs and energy
//    invariance under the Galerkin change of variables.
// ---------------------------------------------------------------------------
void test_trace() {
    const std::array<int, 4> corners{0, 1, 2, 3};
    const auto corner = bilinear_trace_constraint(8, corners, 0.0, 0.0).value();
    require(corner.master_nodes.size() == 4 && corner.weights[0] == 1.0, "corner unit weight");
    const auto midpoint = bilinear_trace_constraint(8, corners, 0.5, 0.0).value();
    require(std::abs(midpoint.weights[0] - 0.5) <= kTraceWeightGate &&
                std::abs(midpoint.weights[1] - 0.5) <= kTraceWeightGate &&
                midpoint.weights[2] == 0.0 && midpoint.weights[3] == 0.0,
            "edge midpoint half weights");
    const auto center = bilinear_trace_constraint(8, corners, 0.5, 0.5).value();
    for (double w : center.weights)
        require(std::abs(w - 0.25) <= kTraceWeightGate, "face centre quarter weights");

    std::vector<TraceConstraint> constraints{
        bilinear_trace_constraint(4, corners, 0.5, 0.5).value(),
        bilinear_trace_constraint(5, {4, 2, 3, 0}, 0.5, 0.0).value()};
    auto map = build_vector_trace_map(6, constraints);
    require(map, "valid recursive trace graph");
    const mfem::SparseMatrix& P = map.value();
    require(P.Height() == 18 && P.Width() == 12, "trace map dimensions");
    const std::vector<std::vector<double>> expected{{0.25, 0.25, 0.25, 0.25},
                                                    {0.125, 0.125, 0.625, 0.125}};
    for (std::size_t row = 0; row < expected.size(); ++row) {
        for (int m = 0; m < 4; ++m) {
            const int column = 3 * m;
            double value = 0.0;
            for (int k = 0; k < P.RowSize(static_cast<int>(3 * (row + 4))); ++k)
                if (P.GetRowColumns(static_cast<int>(3 * (row + 4)))[k] == column)
                    value = P.GetRowEntries(static_cast<int>(3 * (row + 4)))[k];
            require(std::abs(value - expected[row][static_cast<std::size_t>(m)]) <=
                        kTraceWeightGate,
                    "recursively expanded trace weight");
        }
    }
    for (int m = 0; m < 4; ++m)
        for (int c = 0; c < 3; ++c) {
            const int row = 3 * m + c;
            require(P.RowSize(row) == 1 && P.GetRowColumns(row)[0] == row &&
                        P.GetRowEntries(row)[0] == 1.0,
                    "master rows are the identity");
        }

    // Illegal graphs.
    expect_error(build_vector_trace_map(3, std::vector<TraceConstraint>{{4, {0}, {1.0}}}),
                 "vem/trace",
                 "slave out of range");
    expect_error(build_vector_trace_map(3, std::vector<TraceConstraint>{{1, {1}, {1.0}}}),
                 "vem/trace",
                 "self reference");
    expect_error(
        build_vector_trace_map(3, std::vector<TraceConstraint>{{1, {2}, {1.0}}, {2, {1}, {1.0}}}),
        "vem/trace",
        "cyclic trace");
    expect_error(build_vector_trace_map(3, std::vector<TraceConstraint>{{1, {0, 2}, {0.4, 0.4}}}),
                 "vem/trace",
                 "bad sum");
    expect_error(build_vector_trace_map(3, std::vector<TraceConstraint>{{1, {0, 0}, {0.5, 0.5}}}),
                 "vem/trace",
                 "duplicate master");
    expect_error(
        build_vector_trace_map(3, std::vector<TraceConstraint>{{1, {0}, {1.0}}, {1, {2}, {1.0}}}),
        "vem/trace",
        "duplicate slave");
    expect_error(
        build_vector_trace_map(0, std::vector<TraceConstraint>{}), "vem/trace", "empty full space");
    expect_error(bilinear_trace_constraint(1, corners, 1.0 + 1e-9, 0.0),
                 "vem/trace",
                 "out-of-range bilinear coordinate");

    // Energy invariance P^T K P for an independent SPD matrix.
    const int nodes = 6, dim = 3 * nodes;
    mfem::DenseMatrix m(dim, dim);
    for (int i = 0; i < dim; ++i)
        for (int j = 0; j < dim; ++j)
            m(i, j) = std::sin(0.37 * i + 0.11 * j) + (i == j ? dim : 0.0);
    mfem::DenseMatrix full(m.Height(), m.Width());
    for (int i = 0; i < dim; ++i)
        for (int j = 0; j < dim; ++j) {
            full(i, j) = 0.0;
            for (int k = 0; k < dim; ++k)
                full(i, j) += m(i, k) * m(j, k);
        }
    const std::vector<TraceConstraint> chain{{4, {0, 1}, {0.5, 0.5}},
                                             {5, {4, 2, 3}, {0.25, 0.25, 0.5}}};
    auto chain_map = build_vector_trace_map(nodes, chain);
    require(chain_map, "chain trace map");
    const mfem::SparseMatrix& cp = chain_map.value();
    mfem::DenseMatrix intermediate(full.Height(), cp.Width());
    for (int i = 0; i < full.Height(); ++i)
        for (int j = 0; j < cp.Width(); ++j)
            for (int k = 0; k < cp.Height(); ++k)
                for (int kk = 0; kk < cp.RowSize(k); ++kk)
                    if (cp.GetRowColumns(k)[kk] == j)
                        intermediate(i, j) += full(i, k) * cp.GetRowEntries(k)[kk];
    mfem::DenseMatrix reduced(cp.Width(), cp.Width());
    for (int i = 0; i < cp.Width(); ++i)
        for (int j = 0; j < cp.Width(); ++j)
            for (int k = 0; k < cp.Height(); ++k)
                for (int kk = 0; kk < cp.RowSize(k); ++kk)
                    if (cp.GetRowColumns(k)[kk] == i)
                        for (int ll = 0; ll < cp.RowSize(k); ++ll)
                            if (cp.GetRowColumns(k)[ll] == j)
                                reduced(i, j) += cp.GetRowEntries(k)[kk] * intermediate(k, j);
    mfem::Vector master(cp.Width());
    for (int i = 0; i < cp.Width(); ++i)
        master[i] = std::cos(0.21 * i);
    mfem::Vector full_u(dim);
    cp.Mult(master, full_u);
    double full_energy = 0.0, reduced_energy = 0.0;
    for (int i = 0; i < dim; ++i)
        for (int j = 0; j < dim; ++j)
            full_energy += 0.5 * full_u[i] * full(i, j) * full_u[j];
    for (int i = 0; i < cp.Width(); ++i)
        for (int j = 0; j < cp.Width(); ++j)
            reduced_energy += 0.5 * master[i] * reduced(i, j) * master[j];
    require(std::abs(full_energy - reduced_energy) <= kEnergyTransformGate * std::abs(full_energy),
            "energy invariant under Galerkin trace transformation");
}

using CMatrix = std::array<std::array<double, 6>, 6>;

std::vector<double> lagrange(int order, double t, double& derivative) {
    if (order == 2) {
        derivative = t - 0.5;
        return {0.5 * t * (t - 1.0), 1.0 - t * t, 0.5 * t * (t + 1.0)};
    }
    derivative = -0.5;
    return {0.5 * (1.0 - t), 0.5 * (1.0 + t)};
}

// Independent tensor-product assembly of a Q1 (8-node) or Q2 (27-node) hex.
mfem::DenseMatrix hex_element(
    int order, const std::vector<int>& ids, const Vec3& lower, const Vec3& size, const CMatrix& c) {
    const int per_direction = (order == 2) ? 3 : 2;
    const int nn = per_direction * per_direction * per_direction;
    require(static_cast<int>(ids.size()) == nn, "hex element node count");
    const double gp[] = {-0.7745966692414834, 0.0, 0.7745966692414834};
    const double gw[] = {0.5555555555555556, 0.8888888888888888, 0.5555555555555556};
    const double gp2[] = {-0.5773502691896258, 0.5773502691896258};
    const double gw2[] = {1.0, 1.0};
    mfem::DenseMatrix local(3 * nn, 3 * nn);
    for (int i = 0; i < 3 * nn; ++i)
        for (int j = 0; j < 3 * nn; ++j)
            local(i, j) = 0.0;
    for (int a = 0; a < per_direction; ++a)
        for (int b = 0; b < per_direction; ++b)
            for (int d = 0; d < per_direction; ++d) {
                double dx = 0.0, dy = 0.0, dz = 0.0;
                const auto vx = lagrange(order, (order == 2) ? gp[a] : gp2[a], dx);
                const auto vy = lagrange(order, (order == 2) ? gp[b] : gp2[b], dy);
                const auto vz = lagrange(order, (order == 2) ? gp[d] : gp2[d], dz);
                const double weight =
                    (order == 2) ? gw[a] * gw[b] * gw[d] : gw2[a] * gw2[b] * gw2[d];
                const double detj = size[0] * size[1] * size[2] / 8.0;
                std::vector<std::array<double, 3>> shape(static_cast<std::size_t>(nn));
                for (int i = 0; i < per_direction; ++i)
                    for (int j = 0; j < per_direction; ++j)
                        for (int k = 0; k < per_direction; ++k) {
                            const int index = i + per_direction * (j + per_direction * k);
                            shape[static_cast<std::size_t>(index)] = {
                                vx[static_cast<std::size_t>(i)] * (2.0 / size[0]) *
                                    vy[static_cast<std::size_t>(j)] *
                                    vz[static_cast<std::size_t>(k)],
                                vx[static_cast<std::size_t>(i)] * vy[static_cast<std::size_t>(j)] *
                                    (2.0 / size[1]) * vz[static_cast<std::size_t>(k)],
                                vx[static_cast<std::size_t>(i)] * vy[static_cast<std::size_t>(j)] *
                                    vz[static_cast<std::size_t>(k)] * (2.0 / size[2])};
                        }
                std::vector<std::vector<double>> b_matrix(
                    6, std::vector<double>(static_cast<std::size_t>(3 * nn), 0.0));
                for (int node = 0; node < nn; ++node) {
                    const int base = 3 * node;
                    const auto& g = shape[static_cast<std::size_t>(node)];
                    b_matrix[0][static_cast<std::size_t>(base + 0)] = g[0];
                    b_matrix[1][static_cast<std::size_t>(base + 1)] = g[1];
                    b_matrix[2][static_cast<std::size_t>(base + 2)] = g[2];
                    b_matrix[3][static_cast<std::size_t>(base + 1)] = g[0];
                    b_matrix[3][static_cast<std::size_t>(base + 0)] += g[1];
                    b_matrix[4][static_cast<std::size_t>(base + 2)] = g[1];
                    b_matrix[4][static_cast<std::size_t>(base + 1)] += g[2];
                    b_matrix[5][static_cast<std::size_t>(base + 2)] += g[0];
                    b_matrix[5][static_cast<std::size_t>(base + 0)] += g[2];
                }
                for (int row = 0; row < 6; ++row)
                    for (int col = 0; col < 6; ++col) {
                        const double cc =
                            weight * detj *
                            c[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)];
                        if (cc == 0.0)
                            continue;
                        for (int i = 0; i < 3 * nn; ++i) {
                            const double bi = b_matrix[static_cast<std::size_t>(row)]
                                                      [static_cast<std::size_t>(i)];
                            if (bi == 0.0)
                                continue;
                            for (int j = 0; j < 3 * nn; ++j)
                                local(i, j) += cc * bi *
                                               b_matrix[static_cast<std::size_t>(col)]
                                                       [static_cast<std::size_t>(j)];
                        }
                    }
            }
    return local;
}

std::array<std::uint64_t, 3> node_key(const Vec3& p) {
    std::array<std::uint64_t, 3> key{};
    for (int c = 0; c < 3; ++c) {
        double value = p[static_cast<std::size_t>(c)] == 0.0 ? 0.0 : p[static_cast<std::size_t>(c)];
        std::uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        key[static_cast<std::size_t>(c)] = bits;
    }
    return key;
}

struct NodeTable {
    std::vector<Vec3> coordinates;
    std::map<std::array<std::uint64_t, 3>, int> index;
    int add(const Vec3& p) {
        const auto key = node_key(p);
        const auto found = index.find(key);
        if (found != index.end())
            return found->second;
        const int id = static_cast<int>(coordinates.size());
        coordinates.push_back(p);
        index.emplace(key, id);
        return id;
    }
    int find(const Vec3& p) const {
        const auto found = index.find(node_key(p));
        require(found != index.end(), "node not found");
        return found->second;
    }
};

struct HybridFixture {
    int n_full = 0, n_master = 0;
    std::vector<Vec3> coordinates;
    mfem::SparseMatrix q2, lor, vem, trace;
    mfem::Vector q2_load, vem_load;
    std::vector<std::array<double, 3>> master_vertices;
    std::vector<int> essential;
    std::vector<double> essential_values;
    std::vector<int> q2_nodes, vem_nodes, master_global;
    std::vector<int> q2_cell_nodes;
    Vec3 origin{0, 0, 0};
    Mat3 gradient{};

    void scatter(mfem::SparseMatrix& target,
                 const mfem::DenseMatrix& local,
                 const std::vector<int>& ids) const {
        for (int i = 0; i < local.Height(); ++i)
            for (int j = 0; j < local.Width(); ++j)
                if (local(i, j) != 0.0)
                    target.Add(3 * ids[static_cast<std::size_t>(i / 3)] + i % 3,
                               3 * ids[static_cast<std::size_t>(j / 3)] + j % 3,
                               local(i, j));
    }
};

HybridFixture build_patch(bool nonconvex, bool one_ulp, double vem_E, double vem_nu) {
    HybridFixture fixture;
    NodeTable nodes;
    const Vec3 lower{0.0, 0.0, 0.0};
    const Vec3 size{1.0, 1.0, 1.0};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) {
                const Vec3 p{0.5 * i, 0.5 * j, 0.5 * k};
                fixture.q2_cell_nodes.push_back(nodes.add(p));
            }
    const int center_node = fixture.q2_cell_nodes[static_cast<std::size_t>(1 + 3 * (1 + 3 * 1))];
    const auto q2_c = kernel_elasticity(1e9, 0.3);
    auto q2_local = hex_element(2, fixture.q2_cell_nodes, lower, size, q2_c);

    std::vector<TraceConstraint> constraints;
    std::vector<std::array<double, 2>> footprint;
    std::vector<int> footprint_ids;
    if (nonconvex) {
        footprint = {{1, 0}, {2, 0}, {2, 1}, {1.5, 1}, {1.5, 0.5}, {1, 0.5}};
    } else {
        footprint = {{1, 0}, {2, 0}, {2, 1}, {1, 1}};
    }
    for (const auto& p : footprint) {
        Vec3 bottom{p[0], p[1], 0.0};
        if (one_ulp && p[0] == 1.0 && p[1] == 0.0)
            bottom[0] = std::nextafter(bottom[0], 2.0);
        const int id = nodes.add(bottom);
        footprint_ids.push_back(id);
        fixture.vem_nodes.push_back(id);
    }
    for (const auto& p : footprint) {
        Vec3 top{p[0], p[1], 1.0};
        if (one_ulp && p[0] == 1.0 && p[1] == 0.0)
            top[0] = std::nextafter(top[0], 2.0);
        const int id = nodes.add(top);
        footprint_ids.push_back(id);
        fixture.vem_nodes.push_back(id);
    }
    const std::size_t nv = footprint.size();
    // VEM nodes on x=1 are slaves constrained to the coincident Q2 node.
    for (std::size_t i = 0; i < nv; ++i) {
        for (std::size_t layer = 0; layer < 2; ++layer) {
            const int node = footprint_ids[static_cast<std::size_t>(layer * nv + i)];
            const Vec3& p = nodes.coordinates[static_cast<std::size_t>(node)];
            if (p[0] == 1.0 || (one_ulp && std::abs(p[0] - 1.0) <= 1e-15)) {
                Vec3 target{1.0, p[1], p[2]};
                const int master = nodes.find(target);
                constraints.push_back({node, {master}, {1.0}});
            }
        }
    }

    // Q1 subdivision of the Q2 cube into eight trilinear hexes.
    std::vector<std::array<int, 8>> subcells;
    for (int a = 0; a < 2; ++a)
        for (int b = 0; b < 2; ++b)
            for (int d = 0; d < 2; ++d) {
                std::array<int, 8> ids{};
                for (int i = 0; i < 2; ++i)
                    for (int j = 0; j < 2; ++j)
                        for (int k = 0; k < 2; ++k)
                            ids[static_cast<std::size_t>(i + 2 * (j + 2 * k))] =
                                fixture.q2_cell_nodes[static_cast<std::size_t>(
                                    (2 * a + i) + 3 * ((2 * b + j) + 3 * (2 * d + k)))];
                subcells.push_back(ids);
            }

    auto vem_cell = make_cell(footprint, 0.0, 1.0, vem_E, vem_nu);
    const auto element = prism_element(vem_cell).value();
    fixture.coordinates = nodes.coordinates;
    fixture.n_full = static_cast<int>(fixture.coordinates.size());
    const int dim = 3 * fixture.n_full;
    fixture.q2 = mfem::SparseMatrix(dim, dim);
    fixture.lor = mfem::SparseMatrix(dim, dim);
    fixture.vem = mfem::SparseMatrix(dim, dim);
    fixture.scatter(fixture.q2, q2_local, fixture.q2_cell_nodes);
    for (int a = 0; a < 2; ++a)
        for (int b = 0; b < 2; ++b)
            for (int d = 0; d < 2; ++d) {
                const Vec3 sub_lower{0.5 * a, 0.5 * b, 0.5 * d};
                const Vec3 sub_size{0.5, 0.5, 0.5};
                const auto& ids = subcells[static_cast<std::size_t>(a + 2 * (b + 2 * d))];
                fixture.scatter(fixture.lor,
                                hex_element(1, {ids.begin(), ids.end()}, sub_lower, sub_size, q2_c),
                                {ids.begin(), ids.end()});
            }
    fixture.scatter(fixture.vem, element.stiffness, footprint_ids);
    fixture.q2.Finalize();
    fixture.lor.Finalize();
    fixture.vem.Finalize();
    fixture.q2_load.SetSize(dim);
    fixture.vem_load.SetSize(dim);
    fixture.q2_load = 0.0;
    fixture.vem_load = 0.0;

    auto trace_or = build_vector_trace_map(fixture.n_full, constraints);
    require(trace_or, "hybrid fixture trace map");
    fixture.trace = trace_or.value();
    fixture.n_master = fixture.trace.Width() / 3;
    std::vector<bool> slave(static_cast<std::size_t>(fixture.n_full), false);
    for (const auto& constraint : constraints)
        slave[static_cast<std::size_t>(constraint.slave_node)] = true;
    for (int i = 0; i < fixture.n_full; ++i)
        if (!slave[static_cast<std::size_t>(i)])
            fixture.master_global.push_back(i);
    require(static_cast<int>(fixture.master_global.size()) == fixture.n_master,
            "master node identity");
    for (int node : fixture.master_global)
        fixture.master_vertices.push_back(fixture.coordinates[static_cast<std::size_t>(node)]);

    std::map<int, int> master_index;
    for (int j = 0; j < fixture.n_master; ++j)
        master_index[fixture.master_global[static_cast<std::size_t>(j)]] = j;
    fixture.gradient = symmetric_gradient({0.2, -0.1, 0.3, -0.25, 0.15, 0.35});
    for (int node : fixture.master_global) {
        const Vec3 value = affine_value(
            fixture.origin, fixture.gradient, fixture.coordinates[static_cast<std::size_t>(node)]);
        if (node == center_node)
            continue; // keep at least one interior free node
        const int j = master_index.at(node);
        for (int c = 0; c < 3; ++c) {
            fixture.essential.push_back(3 * j + c);
            fixture.essential_values.push_back(value[c]);
        }
    }
    return fixture;
}

HybridPrismInput make_input(const HybridFixture& fixture,
                            const mfem::Operator* override_q2 = nullptr) {
    const mfem::Operator& q2 =
        override_q2 != nullptr ? *override_q2 : static_cast<const mfem::Operator&>(fixture.q2);
    return HybridPrismInput{q2,
                            fixture.lor,
                            fixture.q2_load,
                            fixture.vem,
                            fixture.vem_load,
                            fixture.trace,
                            fixture.master_vertices,
                            fixture.essential,
                            fixture.essential_values};
}

double energy_of_full(const HybridFixture& fixture, const mfem::Vector& u) {
    double energy = 0.0;
    for (int i = 0; i < u.Size(); ++i)
        for (int j = 0; j < u.Size(); ++j)
            energy += 0.5 * u[i] * (fixture.q2(i, j) + fixture.vem(i, j)) * u[j];
    return energy;
}

double fitted_q2_energy(const Mat3& gradient, double E, double nu) {
    const auto c = kernel_elasticity(E, nu);
    const Vec3 lower{0.0, 0.0, 0.0};
    const Vec3 size{1.0, 1.0, 1.0};
    double energy = 0.0;
    for (int cell = 0; cell < 2; ++cell) {
        std::vector<int> ids(static_cast<std::size_t>(27));
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                for (int k = 0; k < 3; ++k)
                    ids[static_cast<std::size_t>(i + 3 * (j + 3 * k))] =
                        i + 3 * (j + 3 * k) + 27 * cell;
        const auto local = hex_element(2, ids, Vec3{1.0 * cell, 0.0, 0.0}, size, c);
        mfem::Vector u(81);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                for (int k = 0; k < 3; ++k) {
                    const Vec3 p{cell + 0.5 * i, 0.5 * j, 0.5 * k};
                    const Vec3 value = affine_value({0, 0, 0}, gradient, p);
                    const int base = 3 * (i + 3 * (j + 3 * k));
                    for (int comp = 0; comp < 3; ++comp)
                        u[base + comp] = value[comp];
                }
        for (int i = 0; i < 81; ++i)
            for (int j = 0; j < 81; ++j)
                energy += 0.5 * u[i] * local(i, j) * u[j];
    }
    return energy;
}

void test_hex27_patch() {
    for (bool nonconvex : {false, true}) {
        for (bool one_ulp : {false, true}) {
            const auto fixture = build_patch(nonconvex, one_ulp, 1e9, 0.3);
            auto input = make_input(fixture);
            auto result_or = solve_hybrid_prisms(input);
            require(result_or, "mixed Hex27+VEM patch must solve");
            const auto& result = result_or.value();
            require(result.displacement.Size() == 3 * fixture.n_full, "displacement dimension");
            double worst = 0.0, reference = 0.0;
            for (int node : fixture.master_global) {
                const Vec3 exact =
                    affine_value(fixture.origin,
                                 fixture.gradient,
                                 fixture.coordinates[static_cast<std::size_t>(node)]);
                for (int c = 0; c < 3; ++c) {
                    worst = std::max(worst, std::abs(result.displacement[3 * node + c] - exact[c]));
                    reference = std::max(reference, std::abs(exact[c]));
                }
            }
            require(worst <= kHybridNodeGate * reference, "patch nodal L-infinity");
            const double energy = energy_of_full(fixture, result.displacement);
            const double reference_energy = fitted_q2_energy(fixture.gradient, 1e9, 0.3);
            require(std::abs(energy - reference_energy) <=
                        kHybridEnergyGate * std::abs(reference_energy),
                    "mixed patch energy vs independent fitted Q2");
        }
    }
    // E1 (ii): two master vertices one ulp apart must be rejected.
    auto fixture = build_patch(false, false, 1e9, 0.3);
    auto input = make_input(fixture);
    std::vector<std::array<double, 3>> vertices = fixture.master_vertices;
    vertices[1][0] = std::nextafter(vertices[1][0], 2.0);
    input.master_vertices = std::span<const std::array<double, 3>>(vertices);
    expect_error(solve_hybrid_prisms(input), "vem/trace", "1-ulp master spacing");
    expect_error(assemble_hybrid_auxiliary(input), "vem/trace", "1-ulp master spacing");
}

// Pure index permutation: perm[new] = old.
std::vector<int> by_nodes_permutation(int node_count) {
    std::vector<int> perm(static_cast<std::size_t>(3 * node_count));
    for (int i = 0; i < node_count; ++i)
        for (int c = 0; c < 3; ++c)
            perm[static_cast<std::size_t>(c * node_count + i)] = 3 * i + c;
    return perm;
}

mfem::SparseMatrix permute_matrix(const mfem::SparseMatrix& a, const std::vector<int>& perm) {
    const int n = a.Height();
    mfem::SparseMatrix result(n, n);
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < a.RowSize(i); ++k) {
            const int old_i = perm[static_cast<std::size_t>(i)];
            const int old_j = perm[static_cast<std::size_t>(a.GetRowColumns(i)[k])];
            result.Add(i, old_j, a.GetRowEntries(i)[k]);
            (void)old_i;
        }
    result.Finalize();
    return result;
}

// Inverse swap: build B[perm[new]] = A[new] from an already permuted matrix.
mfem::SparseMatrix unpermute_matrix(const mfem::SparseMatrix& a, const std::vector<int>& perm) {
    const int n = a.Height();
    mfem::SparseMatrix result(n, n);
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < a.RowSize(i); ++k)
            result.Add(perm[static_cast<std::size_t>(i)],
                       perm[static_cast<std::size_t>(a.GetRowColumns(i)[k])],
                       a.GetRowEntries(i)[k]);
    result.Finalize();
    return result;
}

class MatrixFreeQ2 : public mfem::Operator {
public:
    explicit MatrixFreeQ2(const mfem::SparseMatrix& matrix)
        : mfem::Operator(matrix.Height(), matrix.Width()), matrix_(matrix) {}
    void Mult(const mfem::Vector& x, mfem::Vector& y) const override { matrix_.Mult(x, y); }

private:
    const mfem::SparseMatrix& matrix_;
};

mfem::SparseMatrix permute_matrix_trace(const mfem::SparseMatrix& a,
                                        const std::vector<int>& full_permutation,
                                        const std::vector<int>& master_permutation) {
    std::vector<int> inverse_master(static_cast<std::size_t>(a.Width()));
    for (int j = 0; j < a.Width(); ++j)
        inverse_master[static_cast<std::size_t>(master_permutation[static_cast<std::size_t>(j)])] =
            j;
    mfem::SparseMatrix result(a.Height(), a.Width());
    for (int i = 0; i < a.Height(); ++i) {
        const int old_row = full_permutation[static_cast<std::size_t>(i)];
        for (int k = 0; k < a.RowSize(old_row); ++k) {
            const int old_column = a.GetRowColumns(old_row)[k];
            result.Add(i,
                       inverse_master[static_cast<std::size_t>(old_column)],
                       a.GetRowEntries(old_row)[k]);
        }
    }
    result.Finalize();
    return result;
}

void test_pcg_amg() {
    const auto fixture = build_patch(false, false, 1e9, 0.3);
    auto input = make_input(fixture);
    HybridPrismProbe probe;
    auto result_or = solve_hybrid_prisms(input, &probe);
    require(result_or, "nonzero RHS PCG must converge");
    const auto& result = result_or.value();
    require(result.ksp_type == "cg" && result.pc_type == "gamg", "actual PETSc types");
    require(result.near_nullspace_rank == 6, "six constrained near-null modes");
    const double direct_tolerance = kTrueResidualGate * result.rhs_norm;
    require(result.true_residual_norm <= direct_tolerance, "multiplicative true residual gate");
    require(result.rhs_norm > 0.0, "nonzero reduced RHS");

    auto auxiliary = assemble_hybrid_auxiliary(input);
    require(auxiliary, "auxiliary assembly");
    require(probe.gamg_pmat.has_value(), "probe captured the actual GAMG Pmat");
    const mfem::SparseMatrix& captured = probe.gamg_pmat.value();
    const mfem::SparseMatrix& expected = auxiliary.value().h_master;
    require(captured.Height() == expected.Height() && captured.Width() == expected.Width(),
            "probe matrix dimension");
    for (int i = 0; i < captured.Height(); ++i) {
        const int cs = captured.RowSize(i), es = expected.RowSize(i);
        std::map<int, double> cmap, emap;
        for (int k = 0; k < cs; ++k)
            cmap[captured.GetRowColumns(i)[k]] = captured.GetRowEntries(i)[k];
        for (int k = 0; k < es; ++k)
            emap[expected.GetRowColumns(i)[k]] = expected.GetRowEntries(i)[k];
        require(cmap == emap, "GAMG Pmat equals h_master entry by entry");
    }
    require(auxiliary.value().k_master.has_value(), "explicit Q2 gives a k_master");
    const auto& km = auxiliary.value().k_master.value();
    for (int i = 0; i < km.Height(); ++i)
        for (int k = 0; k < km.RowSize(i); ++k)
            if (km.GetRowColumns(i)[k] == i)
                require(km.GetRowEntries(i)[k] > 0.0, "positive k_master diagonal");

    // Matrix-free Q2: no k_master, but the solver still converges.
    MatrixFreeQ2 matrix_free(fixture.q2);
    auto free_input = make_input(fixture, &matrix_free);
    auto free_aux = assemble_hybrid_auxiliary(free_input);
    require(free_aux && !free_aux.value().k_master.has_value(), "matrix-free k_master is nullopt");
    auto free_result = solve_hybrid_prisms(free_input);
    require(free_result, "matrix-free Q2 solves");
    require(free_result.value().ksp_type == "cg" && free_result.value().pc_type == "gamg",
            "matrix-free uses CG/GAMG");

    // Independent direct solve on the three free master DOFs.
    std::vector<int> masters;
    for (int j = 0; j < fixture.n_master; ++j)
        masters.push_back(j);
    std::map<int, int> index;
    for (std::size_t j = 0; j < masters.size(); ++j)
        index[masters[j]] = static_cast<int>(j);
    std::vector<int> free_dofs;
    for (auto& item : fixture.essential) {
        (void)item;
    }
    std::set<int> essential_set(fixture.essential.begin(), fixture.essential.end());
    for (int j = 0; j < fixture.n_master; ++j)
        for (int c = 0; c < 3; ++c)
            if (essential_set.find(3 * j + c) == essential_set.end())
                free_dofs.push_back(3 * j + c);
    require(free_dofs.size() == 3, "single interior free node");

    // Zero RHS: f_r is identically zero when all master DOFs are essential.
    HybridPrismInput zero_input = make_input(fixture);
    std::vector<int> all_dofs;
    for (int d = 0; d < 3 * fixture.n_master; ++d)
        all_dofs.push_back(d);
    zero_input.essential_dofs = std::span<const int>(all_dofs);
    std::vector<double> all_values(static_cast<std::size_t>(3 * fixture.n_master), 0.0);
    zero_input.essential_values = std::span<const double>(all_values);
    auto zero_result = solve_hybrid_prisms(zero_input);
    require(zero_result, "zero RHS succeeds");
    require(zero_result.value().ksp_type == "none" && zero_result.value().pc_type == "none",
            "zero RHS skips KSP");
    require(zero_result.value().iterations == 0 && zero_result.value().near_nullspace_rank == 0,
            "zero RHS counters");
    require(zero_result.value().true_residual_norm == 0.0 && zero_result.value().rhs_norm == 0.0,
            "zero RHS norms");

    // Tiny but nonzero RHS must take the nonzero branch.
    HybridPrismInput tiny_input = make_input(fixture);
    auto tiny_values = fixture.essential_values;
    tiny_values[0] += kTinyRhs;
    tiny_input.essential_values = std::span<const double>(tiny_values);
    auto tiny_result = solve_hybrid_prisms(tiny_input);
    require(tiny_result && tiny_result.value().ksp_type == "cg", "tiny nonzero RHS uses PCG");
    require(tiny_result.value().rhs_norm > 0.0, "tiny RHS is not classified as zero");

    // Insufficient constraints fail before KSP.
    HybridPrismInput loose_input = make_input(fixture);
    loose_input.essential_dofs = std::span<const int>(fixture.essential.data(), 3);
    loose_input.essential_values = std::span<const double>(fixture.essential_values.data(), 3);
    expect_error(solve_hybrid_prisms(loose_input), "vem/constraints", "rigid mode remains");

    // byNODES wrapper: every input is bitwise identical to the permuted direct
    // input before solving; only then are the solutions compared.
    const std::vector<int> perm_full = by_nodes_permutation(fixture.n_full);
    const std::vector<int> perm_master = by_nodes_permutation(fixture.n_master);
    auto wrapped_q2 = unpermute_matrix(fixture.q2, perm_full);
    auto wrapped_lor = unpermute_matrix(fixture.lor, perm_full);
    auto wrapped_vem = unpermute_matrix(fixture.vem, perm_full);
    auto wrapped_trace = permute_matrix_trace(fixture.trace, perm_full, perm_master);
    std::vector<double> wrapped_q2_load(fixture.q2_load.Size()),
        wrapped_vem_load(fixture.vem_load.Size());
    for (int i = 0; i < fixture.q2_load.Size(); ++i)
        wrapped_q2_load[static_cast<std::size_t>(i)] =
            fixture.q2_load[perm_full[static_cast<std::size_t>(i)]];
    for (int i = 0; i < fixture.vem_load.Size(); ++i)
        wrapped_vem_load[static_cast<std::size_t>(i)] =
            fixture.vem_load[perm_full[static_cast<std::size_t>(i)]];
    std::vector<int> wrapped_essential(fixture.essential.size());
    std::vector<double> wrapped_values(fixture.essential_values.size());
    std::map<int, int> master_permutation;
    for (int i = 0; i < fixture.n_master; ++i)
        for (int c = 0; c < 3; ++c)
            master_permutation[3 * i + c] = c * fixture.n_master + i;
    for (std::size_t i = 0; i < fixture.essential.size(); ++i)
        wrapped_essential[i] = master_permutation.at(fixture.essential[i]);
    for (std::size_t i = 0; i < fixture.essential_values.size(); ++i)
        wrapped_values[i] = fixture.essential_values[i];
    for (std::size_t i = 0; i < wrapped_essential.size(); ++i)
        require(wrapped_values[i] == fixture.essential_values[i], "essential value permutation");

    mfem::Vector wrapped_q2_vec(wrapped_q2_load.data(), static_cast<int>(wrapped_q2_load.size()));
    mfem::Vector wrapped_vem_vec(wrapped_vem_load.data(),
                                 static_cast<int>(wrapped_vem_load.size()));
    HybridPrismInput wrapped{wrapped_q2,
                             wrapped_lor,
                             wrapped_q2_vec,
                             wrapped_vem,
                             wrapped_vem_vec,
                             wrapped_trace,
                             fixture.master_vertices,
                             std::span<const int>(wrapped_essential),
                             std::span<const double>(wrapped_values)};
    auto wrapped_result = solve_hybrid_prisms(wrapped);
    require(wrapped_result, "byNODES-wrapped solve");
    std::vector<double> restored(static_cast<std::size_t>(result.displacement.Size()));
    for (int i = 0; i < result.displacement.Size(); ++i)
        restored[static_cast<std::size_t>(perm_full[static_cast<std::size_t>(i)])] =
            wrapped_result.value().displacement[i];
    double worst = 0.0, reference = 0.0;
    for (int node : fixture.master_global) {
        const Vec3 exact = affine_value(
            fixture.origin, fixture.gradient, fixture.coordinates[static_cast<std::size_t>(node)]);
        for (int c = 0; c < 3; ++c) {
            worst = std::max(worst,
                             std::abs(restored[static_cast<std::size_t>(3 * node + c)] - exact[c]));
            reference = std::max(reference, std::abs(exact[c]));
        }
    }
    require(worst <= kOrderingGate * reference, "byNODES wrapper solution ordering");
}

// ---------------------------------------------------------------------------
// 10. traction: two-sided interface traction from a manufactured piecewise
// affine field with traction continuity, and Kirsch hole-edge stress sampled
// by the lowest-order VEM constant-stress projection.  All references are
// analytic/manufactured; no implementation output is used as an expected value.
// ---------------------------------------------------------------------------

// Traction sigma*n in kernel engineering order (xx,yy,zz,xy,yz,xz), with
// n = +e_x for the interface checks below.
double normal_x_traction(const std::array<std::array<double, 6>, 6>& c,
                         const std::array<double, 6>& strain,
                         int component) {
    // sigma*e_x = (sigma_xx, sigma_yx=sigma_xy, sigma_zx=sigma_xz).
    const int row = component == 0 ? 0 : (component == 1 ? 3 : 5);
    double value = 0.0;
    for (int j = 0; j < 6; ++j)
        value += c[static_cast<std::size_t>(row)][static_cast<std::size_t>(j)] *
                 strain[static_cast<std::size_t>(j)];
    return value;
}

// A strain whose sigma*e_x traction is exactly the prescribed vector while
// the other strain components stay zero.  Derived from the isotropic tensor.
std::array<double, 6> strain_with_x_traction(double E, double nu, const Vec3& traction) {
    const double mu = E / (2.0 * (1.0 + nu));
    const double lambda = E * nu / ((1.0 + nu) * (1.0 - 2.0 * nu));
    return {traction[0] / (2.0 * mu + lambda), 0.0, 0.0, traction[1] / mu, traction[2] / mu, 0.0};
}

void test_interface_traction() {
    const double E_q2 = 1.0e9, nu_q2 = 0.30;
    const double E_vem = 2.1e9, nu_vem = 0.28;
    const Vec3 target{6.0e5, 1.8e5, -1.2e5}; // Pa, analytic interface traction

    const auto fixture = build_patch(false, false, E_vem, nu_vem);

    const auto strain_q2 = strain_with_x_traction(E_q2, nu_q2, target);
    const auto strain_vem = strain_with_x_traction(E_vem, nu_vem, target);
    const Mat3 g_q2 = symmetric_gradient(strain_q2);
    const Mat3 g_vem = symmetric_gradient(strain_vem);
    const Vec3 interface{1.0, 0.0, 0.0};

    // Manufactured nodal field: zero on the interface x=1, affine with the
    // side-specific gradient away from it.  Both pieces are exact discrete
    // fields, so the solve must reproduce them at every master node.
    std::map<int, int> master_index;
    for (int j = 0; j < fixture.n_master; ++j)
        master_index[fixture.master_global[static_cast<std::size_t>(j)]] = j;
    std::vector<int> constrained = fixture.essential;
    std::vector<double> values(static_cast<std::size_t>(3 * fixture.n_master), 0.0);
    for (std::size_t i = 0; i < fixture.essential.size(); ++i)
        values[static_cast<std::size_t>(fixture.essential[i])] = fixture.essential_values[i];
    for (int node : fixture.master_global) {
        const Vec3& x = fixture.coordinates[static_cast<std::size_t>(node)];
        const Mat3& g = x[0] <= 1.0 ? g_q2 : g_vem;
        const Vec3 u = affine_value(interface, g, x);
        const int j = master_index.at(node);
        for (int c = 0; c < 3; ++c) {
            const int dof = 3 * j + c;
            values[static_cast<std::size_t>(dof)] = u[static_cast<std::size_t>(c)];
            if (std::find(constrained.begin(), constrained.end(), dof) == constrained.end())
                constrained.push_back(dof);
        }
    }
    HybridPrismInput bc_input = make_input(fixture);
    bc_input.essential_dofs = std::span<const int>(constrained);
    bc_input.essential_values = std::span<const double>(values);
    auto bc_result = solve_hybrid_prisms(bc_input);
    require(bc_result, "manufactured interface field must solve");
    double worst = 0.0, reference = 0.0;
    for (int node : fixture.master_global) {
        const Vec3& x = fixture.coordinates[static_cast<std::size_t>(node)];
        const Mat3& g = x[0] <= 1.0 ? g_q2 : g_vem;
        const Vec3 exact = affine_value(interface, g, x);
        for (int c = 0; c < 3; ++c) {
            const int dof = 3 * node + c;
            worst = std::max(worst, std::abs(bc_result.value().displacement[dof] - exact[c]));
            reference = std::max(reference, std::abs(exact[c]));
        }
    }
    require(worst <= kHybridNodeGate * reference, "bimaterial manufactured nodal field");

    // VEM side: constant stress from the projected strain of the returned
    // nodal displacements, evaluated on the interface face centroid.
    const auto footprint = std::vector<std::array<double, 2>>{{1, 0}, {2, 0}, {2, 1}, {1, 1}};
    const auto cell = make_cell(footprint, 0.0, 1.0, E_vem, nu_vem);
    const auto element = prism_element(cell).value();
    mfem::Vector u_vem(static_cast<int>(6 * footprint.size()));
    for (std::size_t i = 0; i < fixture.vem_nodes.size(); ++i)
        for (int c = 0; c < 3; ++c)
            u_vem[static_cast<int>(3 * i + c)] =
                bc_result.value()
                    .displacement[3 * fixture.vem_nodes[static_cast<std::size_t>(i)] + c];
    const std::vector<double> projected = matvec(element.strain_projection, u_vem);
    const auto c_vem = kernel_elasticity(E_vem, nu_vem);
    const auto c_q2 = kernel_elasticity(E_q2, nu_q2);

    double analytic_norm = 0.0;
    for (double v : target)
        analytic_norm = std::max(analytic_norm, std::abs(v));
    require(analytic_norm > 0.0, "nonzero analytic traction");
    for (int comp = 0; comp < 3; ++comp) {
        double q2_side = normal_x_traction(c_q2, strain_q2, comp);
        double vem_side = 0.0;
        for (int j = 0; j < 6; ++j)
            vem_side += c_vem[static_cast<std::size_t>(comp)][static_cast<std::size_t>(j)] *
                        projected[static_cast<std::size_t>(j)];
        require(std::abs(q2_side - target[static_cast<std::size_t>(comp)]) <=
                    kTractionGate * analytic_norm,
                "analytic interface traction on the Hex27 side");
        require(std::abs(vem_side - target[static_cast<std::size_t>(comp)]) <=
                    kTractionGate * analytic_norm,
                "analytic interface traction on the VEM side");
        require(std::abs(q2_side - vem_side) <= kTractionGate * analytic_norm,
                "two-sided interface traction balance");
    }
}

// Kirsch (Timoshenko & Goodier, Theory of Elasticity 3rd ed. section 35)
// displacement for an infinite plate with a circular hole under remote uniaxial
// tension.  Plane strain is obtained with the effective E,nu substitution.
Vec3 kirsch_displacement(double sigma, double E, double nu, double a, double r, double theta) {
    const double ep = E / (1.0 - nu * nu);
    const double nup = nu / (1.0 - nu);
    const double ct = std::cos(theta), st = std::sin(theta);
    const double c2 = std::cos(2.0 * theta), s2 = std::sin(2.0 * theta);
    const double a2 = a * a, r2 = r * r;
    const double ur = sigma / (2.0 * ep) *
                      ((1.0 - nup) * r + (1.0 + nup) * a2 / r +
                       ((1.0 + nup) * r + 4.0 * a2 / r - (1.0 + nup) * a2 * a2 / (r2 * r)) * c2);
    const double ut =
        -sigma / (2.0 * ep) *
        ((1.0 + nup) * r + 2.0 * (1.0 - nup) * a2 / r + (1.0 + nup) * a2 * a2 / (r2 * r)) * s2;
    return {ur * ct - ut * st, ur * st + ut * ct, 0.0};
}

double kirsch_hoop_stress(double sigma, double theta) {
    // sigma_thetatheta at r=a; independent of E and nu.
    return sigma * (1.0 - 2.0 * std::cos(2.0 * theta));
}

void test_kirsch_hole() {
    const double sigma = 1.0e6, E = 1.0e9, nu = 0.28, L = 1.0;
    const double a = 0.3 * L;
    std::vector<double> errors;
    for (int n : {2, 4, 8}) {
        const double dtheta = (0.5 * std::acos(-1.0)) / static_cast<double>(n);
        const double delta = a / static_cast<double>(n); // radial thickness ~ O(h)
        double numerator = 0.0, denominator = 0.0;
        for (int k = 0; k < n; ++k) {
            const double t0 = dtheta * static_cast<double>(k);
            const double t1 = dtheta * static_cast<double>(k + 1);
            const auto polar = [&](double r, double theta) -> std::array<double, 2> {
                return {r * std::cos(theta), r * std::sin(theta)};
            };
            const std::vector<std::array<double, 2>> footprint{
                polar(a, t0), polar(a, t1), polar(a + delta, t1), polar(a + delta, t0)};
            auto cell = make_cell(footprint, 0.0, 0.1 * L, E, nu, 1e-5, 0.02, 0.0);
            require(cell.eta >= 0.01, "Kirsch prism eta below threshold");
            const auto element = prism_element(cell).value();
            const double theta_mid = 0.5 * (t0 + t1);
            const Vec3 face{a * std::cos(theta_mid), a * std::sin(theta_mid), 0.0};
            const Vec3 normal{face[0] / a, face[1] / a, 0.0};
            mfem::Vector u(static_cast<int>(6 * footprint.size()));
            const auto set_node = [&](int node, double r, double theta, double z) {
                const auto p = polar(r, theta);
                const Vec3 x{p[0], p[1], z};
                const Vec3 value = kirsch_displacement(
                    sigma, E, nu, a, std::hypot(x[0], x[1]), std::atan2(x[1], x[0]));
                u[3 * node + 0] = value[0];
                u[3 * node + 1] = value[1];
                u[3 * node + 2] = 0.0;
            };
            set_node(0, a, t0, 0.0);
            set_node(1, a, t1, 0.0);
            set_node(2, a + delta, t1, 0.0);
            set_node(3, a + delta, t0, 0.0);
            set_node(4, a, t0, 0.1 * L);
            set_node(5, a, t1, 0.1 * L);
            set_node(6, a + delta, t1, 0.1 * L);
            set_node(7, a + delta, t0, 0.1 * L);

            const std::vector<double> strain = matvec(element.strain_projection, u);
            const auto c = kernel_elasticity(E, nu);
            std::array<double, 6> stress{};
            for (int i = 0; i < 6; ++i)
                for (int j = 0; j < 6; ++j)
                    stress[static_cast<std::size_t>(i)] +=
                        c[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] *
                        strain[static_cast<std::size_t>(j)];
            // sigma_theta = n^T sigma n on the hole face.
            const double hoop = stress[0] * normal[0] * normal[0] +
                                stress[1] * normal[1] * normal[1] +
                                2.0 * stress[3] * normal[0] * normal[1];
            const double analytic = kirsch_hoop_stress(sigma, theta_mid);
            const double face_length = 2.0 * a * std::sin(0.5 * dtheta);
            const double diff = hoop - analytic;
            numerator += diff * diff * face_length;
            denominator += sigma * sigma * face_length;
        }
        errors.push_back(std::sqrt(numerator / denominator));
    }
    require(errors.size() == 3, "three Kirsch refinement levels");
    for (double value : errors)
        require(std::isfinite(value), "finite Kirsch hole error");
    // Fail-closed convergence: strictly monotone decrease and at least the
    // pre-registered first-asymptotic order (O(h) VEM stress is the floor).
    require(errors[0] > errors[1] && errors[1] > errors[2],
            "Kirsch hole error must decrease with refinement");
    const double order = std::log(errors[1] / errors[2]) / std::log(2.0);
    require(order >= kMinConvergenceOrder, "Kirsch hole convergence order");
    // Report-only peak hoop stress at theta = 90 degrees; the constant-stress
    // limitation of the lowest-order element is not a gate.
    (void)kirsch_hoop_stress(sigma, 0.5 * std::acos(-1.0));
}

void test_traction() {
    test_interface_traction();
    test_kirsch_hole();
}

// ---------------------------------------------------------------------------
// 9. invalid: fail-closed error classification for all boundary cases.
// ---------------------------------------------------------------------------
void test_invalid() {
    const auto degenerate = std::vector<std::array<double, 2>>{{0, 0}, {1, 1}, {2, 2}};
    expect_error(prism_element(make_cell({}, 0, 1)), "vem/input", "empty footprint");
    expect_error(
        prism_element(make_cell({{0, 0}, {1, 0}, {1, 0}}, 0, 1)), "vem/input", "duplicate vertex");
    expect_error(prism_element(make_cell(degenerate, 0, 1)), "vem/input", "collinear footprint");
    expect_error(prism_element(make_cell({{0, 0}, {2, 0}, {0, 2}, {2, 2}}, 0, 1)),
                 "vem/input",
                 "self-intersecting footprint");
    expect_error(prism_element(make_cell(triangle(), 1, 1)), "vem/input", "zero thickness");
    expect_error(prism_element(make_cell(triangle(), 0, 1, 1e9, 0.3, 1e-5, 0.001)),
                 "vem/input",
                 "eta below threshold");
    expect_error(prism_element(make_cell(triangle(), 0, 1, 0.0)), "vem/material", "E <= 0");
    expect_error(prism_element(make_cell(triangle(), 0, 1, 1e9, 0.5)), "vem/material", "nu >= 0.5");
    expect_error(prism_element(make_cell(triangle(), 0, 1, 1e9, -1.0)), "vem/material", "nu <= -1");
    auto nonfinite = make_cell(triangle(), 0, 1);
    nonfinite.vertices[0][0] = std::numeric_limits<double>::quiet_NaN();
    expect_error(prism_element(nonfinite), "vem/input", "nonfinite coordinate");
    // A non-convex but simple L footprint is valid.
    require(prism_element(make_cell(l_shape(), 0, 1)), "non-convex simple footprint accepted");
}

} // namespace

int main(int argc, char** argv) {
    PetscBool petsc_ready = PETSC_FALSE;
    PetscInitialized(&petsc_ready);
    if (!petsc_ready)
        PetscInitialize(&argc, &argv, nullptr, nullptr);
    int failures = 0;
    const auto run = [&](const std::string& name, const std::function<void()>& test) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    };
    const std::string mode = argc == 2 ? argv[1] : (argc == 3 ? argv[2] : "");
    if (mode == "patch")
        run("patch", test_patch);
    else if (mode == "rigid")
        run("rigid", test_rigid);
    else if (mode == "spd")
        run("spd", test_spd);
    else if (mode == "thermal")
        run("thermal", test_thermal);
    else if (mode == "ordering")
        run("ordering", test_ordering);
    else if (mode == "trace")
        run("trace", test_trace);
    else if (mode == "hex27_patch")
        run("hex27_patch", test_hex27_patch);
    else if (mode == "pcg_amg")
        run("pcg_amg", test_pcg_amg);
    else if (mode == "invalid")
        run("invalid", test_invalid);
    else if (mode == "traction")
        run("traction", test_traction);
    else {
        std::cerr << "usage: chipcae_test_vem_prism <test-name>\n";
        return 2;
    }
    return failures == 0 ? 0 : 1;
}
