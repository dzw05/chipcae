#include "hybrid_local.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace chipcae::solvers::fvm::detail {
namespace {
using Vector = std::array<long double, 3>;
constexpr long double kAlignmentRoundoff = 128 * std::numeric_limits<double>::epsilon();
constexpr long double kGeometryTolerance = 1e-10L;
constexpr long double kEigenRoundoff = 64 * std::numeric_limits<long double>::epsilon();
constexpr std::size_t kMaxJacobiIterationsPerEntry = 100;
long double dot(const Vector& a, const Vector& b) {
    long double result = 0;
    for (int d = 0; d < 3; ++d)
        result += a[d] * b[d];
    return result;
}

bool orthogonal_box(const std::vector<Vector>& r,
                    const std::vector<Vector>& normals,
                    const std::array<double, 3>& k) {
    if (r.size() != 6)
        return false;
    for (std::size_t i = 0; i < r.size(); ++i) {
        const auto distance = dot(r[i], normals[i]);
        if (!(distance > 0))
            return false;
        Vector tangent{}, kn{};
        for (int d = 0; d < 3; ++d) {
            tangent[d] = r[i][d] - distance * normals[i][d];
            kn[d] = k[d] * normals[i][d];
        }
        if (std::sqrt(dot(tangent, tangent)) > kAlignmentRoundoff * std::sqrt(dot(r[i], r[i])))
            return false;
        const auto principal = dot(kn, normals[i]);
        for (int d = 0; d < 3; ++d)
            tangent[d] = kn[d] - principal * normals[i][d];
        if (std::sqrt(dot(tangent, tangent)) > kAlignmentRoundoff * std::sqrt(dot(kn, kn)))
            return false;
        int opposite = 0;
        for (std::size_t j = 0; j < normals.size(); ++j) {
            if (i == j)
                continue;
            const auto cosine = dot(normals[i], normals[j]);
            if (std::abs(cosine + 1) <= kAlignmentRoundoff)
                ++opposite;
            else if (std::abs(cosine) > kAlignmentRoundoff)
                return false;
        }
        if (opposite != 1)
            return false;
    }
    return true;
}
} // namespace

Expected<LocalHybrid>
build_local_hybrid(const FvGrid& grid, std::size_t c, const std::array<double, 3>& k) {
    auto geometry = geometry_defect(grid, c);
    if (!geometry)
        return geometry.error();
    auto bad = [&](const std::string& reason) -> mesh::Error {
        return {"fvm/hmm", "INTERNAL: gid=" + std::to_string(grid.cv_elem_gid[c]) + " " + reason};
    };
    for (auto conductivity : k)
        if (!(conductivity > 0) || !std::isfinite(conductivity))
            return bad("nonpositive or nonfinite conductivity");
    const auto n = static_cast<std::size_t>(grid.cv_face_off[c + 1] - grid.cv_face_off[c]);
    const long double volume = grid.cv_volume[c];
    std::vector<Vector> r(n), area_vector(n), normals(n);
    Dense area(n), residual(n * n);
    Vector closure{};
    long double surface_area = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& face =
            grid.faces[grid.cv_faces[grid.cv_face_off[c] + static_cast<std::int64_t>(i)]];
        const auto sign = face.lo == static_cast<std::int64_t>(c) ? 1 : -1;
        for (int d = 0; d < 3; ++d) {
            area_vector[i][d] = sign * static_cast<long double>(face.area_vector[d]);
            r[i][d] = static_cast<long double>(face.centroid[d]) - grid.cv_centroid[c][d];
            closure[d] += area_vector[i][d];
        }
        area[i] = std::sqrt(dot(area_vector[i], area_vector[i]));
        if (!(area[i] > 0) || std::abs(area[i] - face.area) > kGeometryTolerance * face.area)
            return bad("inconsistent face area vector");
        for (int d = 0; d < 3; ++d)
            normals[i][d] = area_vector[i][d] / area[i];
        surface_area += area[i];
    }
    if (std::sqrt(dot(closure, closure)) > kGeometryTolerance * surface_area)
        return bad("surface is not closed");

    LocalHybrid out;
    out.W.assign(n * n, 0);
    out.uses_tpfa = orthogonal_box(r, normals, k);
    if (out.uses_tpfa) {
        for (std::size_t i = 0; i < n; ++i) {
            long double normal_k = 0;
            for (int d = 0; d < 3; ++d)
                normal_k += normals[i][d] * k[d] * normals[i][d];
            out.W[i * n + i] = area[i] * normal_k / dot(r[i], normals[i]);
        }
    } else {
        // Droniou--Eymard--Gallouet--Herbin, M3AS 20 (2010),
        // doi:10.1142/S0218202510004222, (2.17),(2.19),(2.25):
        //   G = N^T/V, E = I-RG, W = V G^T K G + E^T B E.
        // N contains OUTWARD AREA vectors, so fluxes here are integrated.
        // This is the primal counterpart of consistency + positive complement
        // stabilization in Brezzi--Lipnikov--Shashkov, SINUM 43 (2005),
        // doi:10.1137/040613950. It is derived directly, without inverting a
        // flux mass matrix (which magnifies roundoff on tiny face pieces).
        //
        // Fixed SPD member of the generalized hybrid family:
        //   ell = 3V / sum_f A_f, B_ff = A_f (n_f^T K n_f) / ell.
        // ell is the volume-to-surface length (the common pyramid height on a
        // cube), NOT a signed centre-to-plane distance or an empirical floor.
        // For shape-regular cells, A/ell has the diffusion energy scaling.
        // No user coefficient is exposed. Concavity needs no distance sign.
        //
        // N^T R = V I implies E R=0 and W R=N K. Also z^T W z=0 implies
        // Gz=0 and Ez=0; then Ez=z, hence z=0. Thus W is SPD algebraically,
        // including when x_c is outside a concave cell. Convergence on the
        // production concave sequence is checked by manufactured solutions;
        // the literature's geometric hypotheses are not asserted for all cuts.
        const long double length = 3 * volume / surface_area;
        Dense stabilization(n);
        for (std::size_t i = 0; i < n; ++i) {
            long double normal_k = 0;
            for (int d = 0; d < 3; ++d)
                normal_k += normals[i][d] * k[d] * normals[i][d];
            stabilization[i] = area[i] * normal_k / length;
            for (std::size_t j = 0; j < n; ++j)
                residual[i * n + j] = (i == j ? 1 : 0) - dot(r[i], area_vector[j]) / volume;
        }
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j <= i; ++j) {
                long double entry = 0;
                for (int d = 0; d < 3; ++d)
                    entry += area_vector[i][d] * k[d] * area_vector[j][d] / volume;
                for (std::size_t f = 0; f < n; ++f)
                    entry += residual[f * n + i] * stabilization[f] * residual[f * n + j];
                out.W[i * n + j] = out.W[j * n + i] = entry;
            }
    }

    // Factor the actual stiffness. No eigenvalue clipping or diagonal repair.
    out.L.assign(n * n, 0);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j <= i; ++j) {
            auto entry = out.W[i * n + j];
            for (std::size_t p = 0; p < j; ++p)
                entry -= out.L[i * n + p] * out.L[j * n + p];
            if (i == j) {
                if (!(entry > 0) || !std::isfinite(entry))
                    return bad("nonpositive hybrid Cholesky pivot");
                out.L[i * n + j] = std::sqrt(entry);
            } else
                out.L[i * n + j] = entry / out.L[j * n + j];
        }
    Dense eigen = out.W;
    bool converged = false;
    for (std::size_t iteration = 0; iteration < kMaxJacobiIterationsPerEntry * n * n; ++iteration) {
        std::size_t p = 0, q = 0;
        long double maximum = 0, scale = 0;
        for (std::size_t i = 0; i < n; ++i) {
            scale = std::max(scale, std::abs(eigen[i * n + i]));
            for (std::size_t j = i + 1; j < n; ++j)
                if (std::abs(eigen[i * n + j]) > maximum) {
                    maximum = std::abs(eigen[i * n + j]);
                    p = i;
                    q = j;
                }
        }
        if (maximum <= kEigenRoundoff * scale) {
            converged = true;
            break;
        }
        // Orthogonal similarity J^T A J with the angle eliminating A_pq.
        const auto angle =
            .5L * std::atan2(2 * eigen[p * n + q], eigen[q * n + q] - eigen[p * n + p]);
        const auto cs = std::cos(angle), sn = std::sin(angle);
        const auto pp = eigen[p * n + p], pq = eigen[p * n + q], qq = eigen[q * n + q];
        for (std::size_t i = 0; i < n; ++i)
            if (i != p && i != q) {
                const auto ip = eigen[i * n + p], iq = eigen[i * n + q];
                eigen[i * n + p] = eigen[p * n + i] = cs * ip - sn * iq;
                eigen[i * n + q] = eigen[q * n + i] = sn * ip + cs * iq;
            }
        eigen[p * n + p] = cs * cs * pp - 2 * cs * sn * pq + sn * sn * qq;
        eigen[q * n + q] = sn * sn * pp + 2 * cs * sn * pq + cs * cs * qq;
        eigen[p * n + q] = eigen[q * n + p] = 0;
    }
    if (!converged)
        return bad("hybrid symmetric eigensolve did not converge");
    auto smallest = eigen[0], largest = eigen[0];
    for (std::size_t i = 0; i < n; ++i) {
        smallest = std::min(smallest, eigen[i * n + i]);
        largest = std::max(largest, eigen[i * n + i]);
    }
    if (!(smallest > 0))
        return bad("nonpositive hybrid eigenvalue");
    out.condition = static_cast<double>(largest / smallest);
    if (!std::isfinite(out.condition))
        return bad("nonfinite hybrid condition number");
    out.b.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j)
            out.b[i] += out.W[i * n + j];
        out.alpha += out.b[i];
    }
    if (!(out.alpha > 0) || !std::isfinite(out.alpha))
        return bad("nonpositive hybrid condensation alpha");
    out.S.resize(n * n);
    for (std::size_t i = 0; i < n; ++i) {
        long double sum = 0;
        for (std::size_t j = 0; j < n; ++j)
            if (i != j) {
                out.S[i * n + j] = out.W[i * n + j] - out.b[i] * out.b[j] / out.alpha;
                sum += out.S[i * n + j];
            }
        out.S[i * n + i] = -sum; // Preserve the constant nullspace in assembly/recovery.
    }
    return out;
}
} // namespace chipcae::solvers::fvm::detail
