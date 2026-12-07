#include "vem_prism.hpp"

#include "chipcae/mesh/cut/detail/convex_pieces.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <map>
#include <utility>

namespace chipcae::fem::detail {
namespace {

constexpr double kWeightSumTolerance = 1e-12;
constexpr double kMasterSpacingTolerance = 1e-14;

bool finite(double v) {
    return std::isfinite(v);
}

void zero(mfem::DenseMatrix& a) {
    for (int i = 0; i < a.Height(); ++i)
        for (int j = 0; j < a.Width(); ++j)
            a(i, j) = 0.0;
}

// C = A * B with explicit loops; avoids relying on MFEM's overloaded free
// functions and keeps the projection arithmetic auditable.
void multiply(const mfem::DenseMatrix& a, const mfem::DenseMatrix& b, mfem::DenseMatrix& c) {
    if (a.Width() != b.Height() || c.Height() != a.Height() || c.Width() != b.Width())
        c.SetSize(a.Height(), b.Width());
    zero(c);
    for (int i = 0; i < a.Height(); ++i)
        for (int k = 0; k < a.Width(); ++k) {
            const double v = a(i, k);
            if (v == 0.0)
                continue;
            for (int j = 0; j < b.Width(); ++j)
                c(i, j) += v * b(k, j);
        }
}

// C = A^T * B.
void multiply_at_b(const mfem::DenseMatrix& a, const mfem::DenseMatrix& b, mfem::DenseMatrix& c) {
    if (a.Height() != b.Height() || c.Height() != a.Width() || c.Width() != b.Width())
        c.SetSize(a.Width(), b.Width());
    zero(c);
    for (int k = 0; k < a.Height(); ++k)
        for (int i = 0; i < a.Width(); ++i) {
            const double v = a(k, i);
            if (v == 0.0)
                continue;
            for (int j = 0; j < b.Width(); ++j)
                c(i, j) += v * b(k, j);
        }
}

struct Plan {
    // Ring positions in CCW order and their input-vertex identities.
    std::vector<int> ring_to_input;
    double area = 0.0;
};

bool valid_footprint(const PrismCellInput& cell, Plan& plan) {
    const std::size_t n = cell.vertices.size();
    if (n < 3)
        return false;
    for (const auto& p : cell.vertices)
        if (!finite(p[0]) || !finite(p[1]))
            return false;
    // No duplicate (including an explicit closing point) and no zero-length edge.
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j)
            if (cell.vertices[i] == cell.vertices[j])
                return false;

    using chipcae::mesh::cut::detail::Ring2;
    Ring2 raw;
    raw.reserve(n);
    for (const auto& p : cell.vertices)
        raw.push_back({p[0], p[1]});
    if (chipcae::mesh::cut::detail::zero_area_nonsimple(raw))
        return false;

    double twice_area = 0.0;
    for (std::size_t i = 1; i + 1 < n; ++i) {
        const double ax = cell.vertices[i][0] - cell.vertices[0][0];
        const double ay = cell.vertices[i][1] - cell.vertices[0][1];
        const double bx = cell.vertices[i + 1][0] - cell.vertices[0][0];
        const double by = cell.vertices[i + 1][1] - cell.vertices[0][1];
        twice_area += ax * by - ay * bx;
    }
    if (!finite(twice_area) || twice_area == 0.0)
        return false;

    plan.area = 0.5 * std::abs(twice_area);
    std::vector<int> order(n);
    for (std::size_t i = 0; i < n; ++i)
        order[i] = static_cast<int>(i);
    if (twice_area < 0.0)
        std::reverse(order.begin(), order.end());
    const auto yx_less = [&](int a, int b) {
        const auto& pa = cell.vertices[static_cast<std::size_t>(a)];
        const auto& pb = cell.vertices[static_cast<std::size_t>(b)];
        return pa[1] < pb[1] || (pa[1] == pb[1] && pa[0] < pb[0]);
    };
    std::rotate(order.begin(), std::min_element(order.begin(), order.end(), yx_less), order.end());
    Ring2 ccw;
    ccw.reserve(n);
    for (int id : order)
        ccw.push_back(raw[static_cast<std::size_t>(id)]);

    // A redundant collinear vertex is legal and keeps its degree of freedom;
    // it is dropped only from the topology copy handed to check_simple (which
    // treats a straight-through chain as backtracking).  Self-intersections
    // are still detected on the coarser ring.
    Ring2 topology = ccw;
    bool removed = true;
    while (removed && topology.size() >= 3) {
        removed = false;
        for (std::size_t i = 0; i < topology.size(); ++i) {
            const std::size_t prev = (i + topology.size() - 1) % topology.size();
            const std::size_t next = (i + 1) % topology.size();
            const double ax = topology[i][0] - topology[prev][0];
            const double ay = topology[i][1] - topology[prev][1];
            const double bx = topology[next][0] - topology[i][0];
            const double by = topology[next][1] - topology[i][1];
            const double cross = ax * by - ay * bx;
            const double dot = ax * bx + ay * by;
            if (cross == 0.0 && dot > 0.0) {
                topology.erase(topology.begin() + static_cast<std::ptrdiff_t>(i));
                removed = true;
                break;
            }
        }
    }
    if (topology.size() < 3 || chipcae::mesh::cut::detail::check_simple(topology).has_value())
        return false;
    plan.ring_to_input = std::move(order);
    return true;
}

} // namespace

Expected<PrismElement> prism_element(const PrismCellInput& cell) {
    const auto& material = cell.material;
    if (!finite(material.young) || !finite(material.poisson) || !finite(material.alpha) ||
        material.young <= 0.0 || material.poisson <= -1.0 || material.poisson >= 0.5)
        return Error{"vem/material", "isotropic material outside admissible range"};
    if (!finite(cell.z0) || !finite(cell.z1) || cell.z1 <= cell.z0)
        return Error{"vem/input", "non-positive prism thickness"};
    if (!finite(cell.eta) || cell.eta < 0.01)
        return Error{"vem/input", "eta below 0.01 or non-finite"};
    if (!finite(cell.delta_temperature))
        return Error{"vem/input", "non-finite temperature rise"};

    Plan plan;
    if (!valid_footprint(cell, plan))
        return Error{"vem/input", "degenerate, duplicate or self-intersecting footprint"};

    const std::size_t n = cell.vertices.size();
    const std::size_t nodes = 2 * n; // 3-D vertices: bottom [0,n), top [n,2n)
    const int dofs = static_cast<int>(3 * nodes);
    const double h = cell.z1 - cell.z0;
    const double volume = plan.area * h;
    if (!(volume > 0.0) || !finite(volume))
        return Error{"vem/input", "non-positive prism volume"};

    // Gradient matrix G (3 x 2n) of the scalar affine projection, assembled
    // from boundary moments via the divergence theorem.  Columns follow the
    // CCW ring order; they are permuted back to input numbering below.
    std::vector<std::vector<double>> g(3, std::vector<double>(nodes, 0.0));
    auto ring_vertex = [&](std::size_t k) -> const std::array<double, 2>& {
        return cell.vertices[static_cast<std::size_t>(plan.ring_to_input[k])];
    };
    const double inv_3v = 1.0 / (3.0 * volume);
    for (std::size_t k = 1; k + 1 < n; ++k) {
        const auto& p0 = ring_vertex(0);
        const auto& pk = ring_vertex(k);
        const auto& pk1 = ring_vertex(k + 1);
        const double tri =
            0.5 * ((pk[0] - p0[0]) * (pk1[1] - p0[1]) - (pk[1] - p0[1]) * (pk1[0] - p0[0]));
        const double c = tri * inv_3v;
        const std::size_t ids[3] = {0, k, k + 1};
        for (std::size_t t = 0; t < 3; ++t) {
            g[2][ids[t]] -= c;     // bottom face, outward normal -e_z
            g[2][n + ids[t]] += c; // top face, outward normal +e_z
        }
    }
    const double inv_4a = 1.0 / (4.0 * plan.area);
    for (std::size_t k = 0; k < n; ++k) {
        const auto& p = ring_vertex(k);
        const auto& q = ring_vertex((k + 1) % n);
        const double dx = q[0] - p[0];
        const double dy = q[1] - p[1];
        const double length = std::hypot(dx, dy);
        if (!(length > 0.0) || !finite(length))
            return Error{"vem/input", "zero-length footprint edge"};
        const double nx = dy / length; // CCW polygon: outward horizontal normal
        const double ny = -dx / length;
        const double c = length * inv_4a;
        const std::size_t b0 = k, b1 = (k + 1) % n;
        for (std::size_t node : {b0, b1, n + b0, n + b1}) {
            g[0][node] += nx * c;
            g[1][node] += ny * c;
        }
    }

    // Map ring columns back to input vertex numbering.
    std::vector<int> input_to_ring(n, 0);
    for (std::size_t k = 0; k < n; ++k)
        input_to_ring[static_cast<std::size_t>(plan.ring_to_input[k])] = static_cast<int>(k);
    std::vector<std::vector<double>> gin(3, std::vector<double>(nodes, 0.0));
    for (std::size_t i = 0; i < n; ++i) {
        const int k = input_to_ring[i];
        for (int q = 0; q < 3; ++q) {
            gin[q][i] = g[q][static_cast<std::size_t>(k)];
            gin[q][n + i] = g[q][n + static_cast<std::size_t>(k)];
        }
    }

    // 3-D node coordinates and their arithmetic mean.
    std::vector<std::array<double, 3>> coordinate(nodes);
    std::array<double, 3> center{0.0, 0.0, 0.0};
    for (std::size_t i = 0; i < n; ++i) {
        coordinate[i] = {cell.vertices[i][0], cell.vertices[i][1], cell.z0};
        coordinate[n + i] = {cell.vertices[i][0], cell.vertices[i][1], cell.z1};
    }
    for (const auto& x : coordinate)
        for (int q = 0; q < 3; ++q)
            center[static_cast<std::size_t>(q)] +=
                x[static_cast<std::size_t>(q)] / static_cast<double>(nodes);

    // Constant-strain projection B (engineering order xx,yy,zz,xy,yz,xz).
    mfem::DenseMatrix B(6, dofs);
    zero(B);
    for (std::size_t i = 0; i < nodes; ++i) {
        const int x = static_cast<int>(3 * i);
        B(0, x + 0) = gin[0][i];
        B(1, x + 1) = gin[1][i];
        B(2, x + 2) = gin[2][i];
        B(3, x + 1) = gin[0][i];
        B(3, x + 0) += gin[1][i];
        B(4, x + 2) = gin[1][i];
        B(4, x + 1) += gin[2][i];
        B(5, x + 2) += gin[0][i];
        B(5, x + 0) += gin[2][i];
    }

    // Scalar affine projection S: 2n x 2n, then tensorised to P_P = S (x) I_3.
    mfem::DenseMatrix P(dofs, dofs);
    zero(P);
    const double uniform = 1.0 / static_cast<double>(nodes);
    for (std::size_t j = 0; j < nodes; ++j)
        for (std::size_t i = 0; i < nodes; ++i) {
            double s = uniform;
            for (int q = 0; q < 3; ++q)
                s += (coordinate[j][static_cast<std::size_t>(q)] -
                      center[static_cast<std::size_t>(q)]) *
                     gin[q][i];
            for (int c = 0; c < 3; ++c)
                P(static_cast<int>(3 * j + c), static_cast<int>(3 * i + c)) = s;
        }

    // Isotropic elasticity in engineering order (xx,yy,zz,xy,yz,xz).
    const double E = material.young;
    const double nu = material.poisson;
    const double mu = E / (2.0 * (1.0 + nu));
    const double lambda = E * nu / ((1.0 + nu) * (1.0 - 2.0 * nu));
    mfem::DenseMatrix C(6, 6);
    zero(C);
    for (int i = 0; i < 3; ++i) {
        C(i, i) = 2.0 * mu + lambda;
        for (int j = 0; j < 3; ++j)
            if (i != j)
                C(i, j) = lambda;
    }
    for (int i = 3; i < 6; ++i)
        C(i, i) = mu;
    if (cell.C) {
        constexpr std::array<std::size_t, 6> order{0, 1, 2, 5, 3, 4};
        for (int i = 0; i < 6; ++i)
            for (int j = 0; j < 6; ++j)
                C(i, j) = (*cell.C)[6 * order[static_cast<std::size_t>(i)] +
                                    order[static_cast<std::size_t>(j)]];
    }

    mfem::DenseMatrix CB(6, dofs), BtCB(dofs, dofs);
    multiply(C, B, CB);
    multiply_at_b(B, CB, BtCB);
    mfem::DenseMatrix consistent(dofs, dofs);
    zero(consistent);
    for (int i = 0; i < dofs; ++i)
        for (int j = 0; j < dofs; ++j)
            consistent(i, j) = volume * BtCB(i, j);

    double trace = 0.0;
    for (int i = 0; i < dofs; ++i)
        trace += consistent(i, i);
    const double tau = trace / 6.0;
    if (!finite(tau) || tau <= 0.0)
        return Error{"vem/material", "non-positive stabilisation coefficient"};

    mfem::DenseMatrix Q(dofs, dofs);
    zero(Q);
    for (int i = 0; i < dofs; ++i) {
        Q(i, i) = 1.0;
        for (int j = 0; j < dofs; ++j)
            Q(i, j) -= P(i, j);
    }
    mfem::DenseMatrix QtQ(dofs, dofs);
    multiply_at_b(Q, Q, QtQ);
    mfem::DenseMatrix stiffness(dofs, dofs);
    zero(stiffness);
    for (int i = 0; i < dofs; ++i)
        for (int j = 0; j < dofs; ++j)
            stiffness(i, j) = consistent(i, j) + tau * QtQ(i, j);

    const double thermal_strain = material.alpha * cell.delta_temperature;
    double ce[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    if (cell.C) {
        for (int i = 0; i < 6; ++i)
            for (int j = 0; j < 3; ++j)
                ce[i] += C(i, j) * cell.alpha3[static_cast<std::size_t>(j)];
        for (double& value : ce)
            value *= cell.delta_temperature;
    } else {
        for (int i = 0; i < 6; ++i)
            for (int j = 0; j < 6; ++j)
                ce[i] += C(i, j) * (j < 3 ? thermal_strain : 0.0);
    }
    mfem::Vector thermal_load(dofs);
    thermal_load = 0.0;
    for (int i = 0; i < dofs; ++i) {
        double value = 0.0;
        for (int k = 0; k < 6; ++k)
            value += B(k, i) * ce[k];
        thermal_load[i] = volume * value;
    }

    PrismElement result;
    result.stiffness = std::move(stiffness);
    result.strain_projection = std::move(B);
    result.affine_projection = std::move(P);
    result.thermal_load = std::move(thermal_load);
    result.volume = volume;
    return result;
}

Expected<TraceConstraint>
bilinear_trace_constraint(int slave_node, const std::array<int, 4>& corners, double s, double t) {
    if (slave_node < 0)
        return Error{"vem/trace", "negative slave node"};
    for (int c : corners)
        if (c < 0)
            return Error{"vem/trace", "negative corner node"};
    for (std::size_t i = 0; i < corners.size(); ++i)
        for (std::size_t j = i + 1; j < corners.size(); ++j)
            if (corners[i] == corners[j])
                return Error{"vem/trace", "duplicate bilinear corner"};
    if (!finite(s) || !finite(t) || s < 0.0 || s > 1.0 || t < 0.0 || t > 1.0)
        return Error{"vem/trace", "bilinear coordinates outside [0,1]"};
    TraceConstraint result;
    result.slave_node = slave_node;
    result.master_nodes.assign(corners.begin(), corners.end());
    result.weights = {(1.0 - s) * (1.0 - t), s * (1.0 - t), s * t, (1.0 - s) * t};
    return result;
}

Expected<mfem::SparseMatrix> build_vector_trace_map(int full_node_count,
                                                    std::span<const TraceConstraint> constraints) {
    if (full_node_count <= 0)
        return Error{"vem/trace", "empty full node space"};
    const int dim = 3 * full_node_count;

    std::vector<bool> is_slave(static_cast<std::size_t>(full_node_count), false);
    std::vector<const TraceConstraint*> by_slave(static_cast<std::size_t>(full_node_count),
                                                 nullptr);
    for (const auto& constraint : constraints) {
        if (constraint.slave_node < 0 || constraint.slave_node >= full_node_count)
            return Error{"vem/trace", "slave node out of range"};
        if (by_slave[static_cast<std::size_t>(constraint.slave_node)] != nullptr)
            return Error{"vem/trace", "duplicate or conflicting slave constraint"};
        by_slave[static_cast<std::size_t>(constraint.slave_node)] = &constraint;
        is_slave[static_cast<std::size_t>(constraint.slave_node)] = true;

        if (constraint.master_nodes.empty() ||
            constraint.master_nodes.size() != constraint.weights.size())
            return Error{"vem/trace", "empty master set or weight mismatch"};
        double sum = 0.0;
        for (std::size_t i = 0; i < constraint.master_nodes.size(); ++i) {
            const int m = constraint.master_nodes[i];
            const double w = constraint.weights[i];
            if (m < 0 || m >= full_node_count)
                return Error{"vem/trace", "master node out of range"};
            for (std::size_t j = 0; j < i; ++j)
                if (constraint.master_nodes[j] == m)
                    return Error{"vem/trace", "duplicate master node"};
            if (!finite(w) || w < 0.0 || w > 1.0)
                return Error{"vem/trace", "illegal trace weight"};
            sum += w;
        }
        if (!finite(sum) || std::abs(sum - 1.0) > kWeightSumTolerance)
            return Error{"vem/trace", "trace weights do not sum to one"};
    }

    std::vector<int> masters;
    for (int i = 0; i < full_node_count; ++i)
        if (!is_slave[static_cast<std::size_t>(i)])
            masters.push_back(i);
    if (masters.empty())
        return Error{"vem/trace", "empty master space"};

    std::map<int, int> master_index;
    for (std::size_t i = 0; i < masters.size(); ++i)
        master_index[masters[i]] = static_cast<int>(i);

    // Recursive expansion to primary masters; state 1 marks an open path.
    std::vector<int> state(static_cast<std::size_t>(full_node_count), 0);
    std::vector<std::map<int, double>> expanded(static_cast<std::size_t>(full_node_count));
    std::function<bool(int)> resolve = [&](int node) -> bool {
        if (state[static_cast<std::size_t>(node)] == 1)
            return false;
        if (state[static_cast<std::size_t>(node)] == 2)
            return true;
        state[static_cast<std::size_t>(node)] = 1;
        if (!is_slave[static_cast<std::size_t>(node)]) {
            expanded[static_cast<std::size_t>(node)][node] = 1.0;
        } else {
            const auto& constraint = *by_slave[static_cast<std::size_t>(node)];
            for (std::size_t k = 0; k < constraint.master_nodes.size(); ++k) {
                const int m = constraint.master_nodes[k];
                if (m == node)
                    return false; // self reference
                if (!resolve(m))
                    return false;
                for (const auto& item : expanded[static_cast<std::size_t>(m)])
                    expanded[static_cast<std::size_t>(node)][item.first] +=
                        constraint.weights[k] * item.second;
            }
        }
        state[static_cast<std::size_t>(node)] = 2;
        return true;
    };
    for (int i = 0; i < full_node_count; ++i)
        if (!resolve(i))
            return Error{"vem/trace", "cyclic, self-referential or illegal trace graph"};
    for (int i = 0; i < full_node_count; ++i) {
        double sum = 0.0;
        for (const auto& item : expanded[static_cast<std::size_t>(i)])
            sum += item.second;
        if (!finite(sum) || std::abs(sum - 1.0) > kWeightSumTolerance)
            return Error{"vem/trace", "expanded trace weights do not sum to one"};
    }

    mfem::SparseMatrix map(dim, 3 * static_cast<int>(masters.size()));
    for (int i = 0; i < full_node_count; ++i) {
        const auto& row = expanded[static_cast<std::size_t>(i)];
        if (row.empty())
            return Error{"vem/trace", "empty trace row"};
        for (const auto& item : row) {
            const int column = master_index.at(item.first);
            for (int c = 0; c < 3; ++c)
                map.Add(3 * i + c, 3 * column + c, item.second);
        }
    }
    map.Finalize();
    return map;
}

} // namespace chipcae::fem::detail
