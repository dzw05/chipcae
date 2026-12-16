#include "vem_k2_wire.hpp"

#include "vem_k2_algebra.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace chipcae::fem::detail {
namespace {
using chipcae::mesh::Error;
constexpr double kTraceGeometryTolerance = 2e-11;
constexpr double kConstraintTolerance = 2e-12;
constexpr double kSymmetryTolerance = 2e-11;
constexpr std::array<std::size_t, 8> kPerimeter{0, 2, 8, 6, 1, 5, 7, 3};
using Key = std::vector<double>;
Key point_key(const K2Point& point) {
    Key result{0};
    for (auto x : point) {
        result.push_back(x == 0.0 ? 0.0 : x);
    }
    return result;
}
Key face_key(std::vector<K2Point> corners) {
    for (auto& p : corners) {
        for (auto& x : p) {
            x = x == 0.0 ? 0.0 : x;
        }
    }
    std::sort(corners.begin(), corners.end());
    Key key{1, static_cast<double>(corners.size())};
    for (const auto& p : corners) {
        key.insert(key.end(), p.begin(), p.end());
    }
    return key;
}
bool same(const std::map<std::size_t, double>& a, const std::map<std::size_t, double>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    auto i = a.begin(), j = b.begin();
    for (; i != a.end(); ++i, ++j) {
        if (i->first != j->first || std::abs(i->second - j->second) > kConstraintTolerance) {
            return false;
        }
    }
    return true;
}
} // namespace
Expected<PrismK2WireAssembly>
assemble_prism_k2_patch(std::span<const PrismK2WireCell> prisms,
                        const Hex27K2Patch& hex,
                        std::span<const SharedQ2K2Face> shared_faces) {
    using namespace k2;
    const std::size_t hex_count = hex.nodes.size();
    if (prisms.empty() || hex_count < 27 || !valid(hex.stiffness) ||
        hex.stiffness.rows != 3 * hex_count || hex.stiffness.cols != 3 * hex_count ||
        hex.load.size() != 3 * hex_count || !finite(hex.load)) {
        return Error{"vem/k2/wire/input", "missing cells or incompatible Hex27 operator/load"};
    }
    for (const auto& p : hex.nodes) {
        if (!finite(p)) {
            return Error{"vem/k2/wire/input", "nonfinite Hex27 node"};
        }
    }
    double stiffness_scale = 0;
    for (const auto x : hex.stiffness.values) {
        stiffness_scale = std::max(stiffness_scale, std::abs(x));
    }
    for (std::size_t i = 0; i < 3 * hex_count; ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            if (std::abs(hex.stiffness(i, j) - hex.stiffness(j, i)) >
                kSymmetryTolerance * stiffness_scale) {
                return Error{"vem/k2/wire/input", "Hex27 elasticity operator must be symmetric"};
            }
        }
    }
    // Validate every supplied face, including unused faces: missing/bad topology
    // is never silently ignored. This subset supports planar bilinear geometry.
    for (const auto& face : hex.faces) {
        std::set<std::size_t> unique;
        for (auto node : face) {
            if (node >= hex_count || !unique.insert(node).second) {
                return Error{"vem/k2/wire/trace", "invalid or duplicate Hex27 face node"};
            }
        }
        const std::array<K2Point, 4> corners{
            hex.nodes[face[0]], hex.nodes[face[2]], hex.nodes[face[8]], hex.nodes[face[6]]};
        auto trace = q2_moment_trace(corners);
        if (!trace) {
            return trace.error();
        }
        const double scale = norm(add(corners[2], corners[0], -1));
        for (std::size_t i = 0; i < 9; ++i) {
            if (norm(add(hex.nodes[face[i]], trace.value().nodes[i], -1)) >
                kTraceGeometryTolerance * scale) {
                return Error{"vem/k2/wire/trace", "Hex27 nodes do not define a planar Q2 face"};
            }
        }
    }
    PrismK2WireAssembly result;
    std::map<Key, std::size_t> entities;
    std::size_t full_count = hex_count;
    for (const auto& prism : prisms) {
        auto element = prism_element_k2(prism.geometry);
        if (!element) {
            return element.error();
        }
        const auto& e = element.value();
        if (prism.full_load.size() != 3 * (e.boundary_dofs + 1) || !finite(prism.full_load)) {
            return Error{"vem/k2/wire/load", "required full prism load missing or incompatible"};
        }
        std::vector<std::size_t> nodes;
        const std::size_t point_count = 5 * prism.geometry.vertices.size();
        for (std::size_t a = 0; a < e.boundary_dofs; ++a) {
            auto key = a < point_count ? point_key(e.dof_points[a])
                                       : face_key(e.faces[a - point_count].corners);
            auto [entry, inserted] = entities.emplace(std::move(key), full_count);
            if (inserted) {
                ++full_count;
            }
            nodes.push_back(entry->second);
        }
        result.cell_boundary_nodes.push_back(std::move(nodes));
        result.elements.push_back(std::move(element.value()));
    }
    std::set<std::pair<std::size_t, std::size_t>> attached;
    std::map<std::size_t, std::map<std::size_t, double>> constraints;
    for (const auto& shared : shared_faces) {
        if (shared.prism_cell >= prisms.size() || shared.hex_face >= hex.faces.size() ||
            shared.prism_face >= result.elements[shared.prism_cell].faces.size() ||
            !attached.emplace(shared.prism_cell, shared.prism_face).second) {
            return Error{"vem/k2/wire/trace", "invalid or repeated shared-face attachment"};
        }
        const auto& e = result.elements[shared.prism_cell];
        const auto& face = e.faces[shared.prism_face];
        if (face.corners.size() != 4) {
            return Error{"vem/k2/wire/trace", "Hex27 interface requires a quadrilateral face"};
        }
        const std::array<K2Point, 4> corners{
            face.corners[0], face.corners[1], face.corners[2], face.corners[3]};
        auto trace = q2_moment_trace(corners);
        if (!trace) {
            return trace.error();
        }
        std::array<std::size_t, 9> matching{};
        std::set<std::size_t> unique;
        const auto& hex_face = hex.faces[shared.hex_face];
        const double scale = std::sqrt(face.area);
        for (std::size_t i = 0; i < 9; ++i) {
            bool found = false;
            for (auto node : hex_face) {
                if (norm(add(trace.value().nodes[i], hex.nodes[node], -1)) <=
                    kTraceGeometryTolerance * scale) {
                    if (found) {
                        return Error{"vem/k2/wire/trace", "ambiguous Q2 interface node"};
                    }
                    matching[i] = node;
                    found = true;
                }
            }
            if (!found || !unique.insert(matching[i]).second) {
                return Error{"vem/k2/wire/trace", "shared faces have different geometry"};
            }
        }
        for (std::size_t a = 0; a < 9; ++a) {
            const auto slave = result.cell_boundary_nodes[shared.prism_cell][face.dofs[a]];
            std::map<std::size_t, double> weights;
            if (a < 8) {
                weights[matching[kPerimeter[a]]] = 1;
            } else {
                for (std::size_t i = 0; i < 9; ++i) {
                    weights[matching[i]] = trace.value().nodal_to_moments(8, i);
                }
            }
            auto [entry, inserted] = constraints.emplace(slave, weights);
            if (!inserted && !same(entry->second, weights)) {
                return Error{"vem/k2/wire/constraint",
                             "conflicting constraints at a shared entity"};
            }
        }
    }
    std::vector<std::size_t> master_column(full_count, full_count);
    for (std::size_t a = 0; a < full_count; ++a) {
        if (!constraints.contains(a)) {
            master_column[a] = result.independent_nodes.size();
            result.independent_nodes.push_back(a);
        }
    }
    const std::size_t reduced = result.independent_nodes.size();
    result.scalar_trace = K2Matrix(full_count, reduced);
    for (std::size_t a = 0; a < reduced; ++a) {
        result.scalar_trace(result.independent_nodes[a], a) = 1;
    }
    for (const auto& [slave, weights] : constraints) {
        K2TraceConstraint constraint;
        constraint.slave = slave;
        for (const auto& [master, weight] : weights) {
            result.scalar_trace(slave, master_column[master]) = weight;
            constraint.masters.push_back(master);
            constraint.weights.push_back(weight);
        }
        result.constraints.push_back(std::move(constraint));
    }
    result.stiffness = K2Matrix(3 * reduced, 3 * reduced);
    result.load.resize(3 * reduced);
    // Assemble each transformed local block, avoiding a dense full operator.
    const auto accumulate = [&](const K2Matrix& stiffness,
                                std::span<const double> load,
                                const std::vector<std::size_t>& nodes) {
        for (std::size_t a = 0; a < nodes.size(); ++a) {
            for (std::size_t i = 0; i < reduced; ++i) {
                const double ta = result.scalar_trace(nodes[a], i);
                if (ta == 0) {
                    continue;
                }
                for (std::size_t c = 0; c < 3; ++c) {
                    result.load[3 * i + c] += ta * load[3 * a + c];
                }
                for (std::size_t b = 0; b < nodes.size(); ++b) {
                    for (std::size_t j = 0; j < reduced; ++j) {
                        const double tb = result.scalar_trace(nodes[b], j);
                        if (tb == 0) {
                            continue;
                        }
                        for (std::size_t c = 0; c < 3; ++c) {
                            for (std::size_t d = 0; d < 3; ++d) {
                                result.stiffness(3 * i + c, 3 * j + d) +=
                                    ta * stiffness(3 * a + c, 3 * b + d) * tb;
                            }
                        }
                    }
                }
            }
        }
    };
    std::vector<std::size_t> hex_nodes(hex_count);
    for (std::size_t i = 0; i < hex_count; ++i) {
        hex_nodes[i] = i;
    }
    accumulate(hex.stiffness, hex.load, hex_nodes);
    for (std::size_t c = 0; c < prisms.size(); ++c) {
        auto load = prism_k2_condense_load(result.elements[c], prisms[c].full_load);
        if (!load) {
            return load.error();
        }
        accumulate(
            result.elements[c].condensed_stiffness, load.value(), result.cell_boundary_nodes[c]);
    }
    if (!valid(result.stiffness) || !finite(result.load)) {
        return Error{"vem/k2/wire/assembly", "nonfinite constrained operator or load"};
    }
    return result;
}
} // namespace chipcae::fem::detail
