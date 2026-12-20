// SPDX-License-Identifier: Apache-2.0
#include "geometry.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>

namespace screen_mapping_gate {
Status check_relative_error(double e) {
    return std::isfinite(e) && std::abs(e) <= 1e-12 ? Status::pass : Status::fail;
}
std::size_t cell_index(
    std::size_t i, std::size_t j, std::size_t k, std::size_t nx, std::size_t ny, std::size_t nz) {
    if (!nx || !ny || !nz || i >= nx || j >= ny || k >= nz ||
        nx > std::numeric_limits<std::size_t>::max() / ny ||
        nx * ny > std::numeric_limits<std::size_t>::max() / nz)
        throw std::out_of_range("invalid cell index");
    return (j * nx + i) * nz + k;
}
namespace {
bool finite_positive(double v) {
    return std::isfinite(v) && v > 0;
}
Status volume(double mapped, double expected, bool known) {
    if (!std::isfinite(mapped) || mapped < 0)
        return Status::fail;
    if (!known)
        return Status::unverified;
    if (expected == 0)
        return mapped == 0 ? Status::pass : Status::fail;
    return check_relative_error((mapped - expected) / expected);
}
} // namespace
Report check_mapping(const LayoutV1& l, const MappingObservationV1& o) {
    Report r;
    const auto emit = [&](std::string check,
                          std::string object,
                          Status status,
                          double value,
                          std::string unit,
                          std::string reason = "") {
        r.checks.push_back({std::move(check),
                            std::move(object),
                            status,
                            value,
                            std::move(unit),
                            std::move(reason)});
    };
    const auto bad = [&](const std::string& id, const std::string& reason) {
        emit("input", id, Status::fail, 0, "1", reason);
    };
    if (l.schema != "mapping-layout/1" || !finite_positive(l.metres_per_dbu) ||
        !std::isfinite(l.source_power) || !l.required_geometry || l.layers.empty() ||
        l.materials.empty()) {
        bad("layout", "invalid layout schema, scale, source, or required geometry");
        return r;
    }
    if (o.schema != "mapping-observation/1" ||
        (o.tensor_kind != "diag3" && o.tensor_kind != "scalar")) {
        bad("observation", "unsupported schema or tensor enum");
        return r;
    }
    std::size_t count = 1;
    const std::array<const std::vector<std::int64_t>*, 3> axes{&l.x, &l.y, &l.z};
    for (std::size_t a = 0; a < 3; ++a) {
        const auto n = l.dimensions[a];
        const auto& axis = *axes[a];
        if (!n || n == std::numeric_limits<std::size_t>::max() ||
            count > std::numeric_limits<std::size_t>::max() / n || axis.size() != n + 1) {
            bad("layout", "invalid dimensions or size-product overflow");
            return r;
        }
        count *= n;
        for (std::size_t i = 0; i < axis.size(); ++i)
            if (axis[i] < -1'000'000 || axis[i] > 1'000'000 || (i && axis[i] <= axis[i - 1])) {
                bad("layout", "axes must be strictly increasing in exact synthetic domain");
                return r;
            }
    }
    std::set<std::string> ids;
    std::map<std::string, std::size_t> layers;
    const auto unique = [&](const std::string& id) {
        if (id.empty() || !ids.insert(id).second) {
            bad(id, "empty or duplicate unique identity");
            return false;
        }
        return true;
    };
    for (std::size_t a = 0; a < l.layers.size(); ++a) {
        const auto& t = l.layers[a];
        if (!unique(t.id))
            return r;
        if (t.top <= t.bottom || t.bottom < -1'000'000 || t.top > 1'000'000 ||
            (a && t.bottom < l.layers[a - 1].top)) {
            bad(t.id, "invalid thickness or overlapping layer order");
            return r;
        }
        layers.emplace(t.id, a);
    }
    std::map<std::string, double> materials;
    for (const auto& m : l.materials) {
        if (!unique(m.id))
            return r;
        if (!finite_positive(m.conductivity)) {
            bad(m.id, "invalid conductivity");
            return r;
        }
        materials.emplace(m.id, m.conductivity);
    }
    if (!materials.contains("dielectric") || !materials.contains("copper")) {
        bad("layout", "missing required material");
        return r;
    }
    for (const auto& p : l.copper) {
        if (!unique(p.id))
            return r;
        if (!layers.contains(p.layer)) {
            bad(p.id, "unresolved layer");
            return r;
        }
        try {
            detail::validate_polygon(p);
        } catch (const std::exception& e) {
            bad(p.id, e.what());
            return r;
        }
    }
    std::map<std::string, const Via*> vias;
    for (const auto& v : l.vias) {
        if (!unique(v.id))
            return r;
        if (!layers.contains(v.first_layer) || !layers.contains(v.last_layer) ||
            layers.at(v.first_layer) >= layers.at(v.last_layer) || v.inner_radius < 0 ||
            v.outer_radius <= v.inner_radius || v.outer_radius > 1'000'000 ||
            v.center.x < -1'000'000 || v.center.x > 1'000'000 || v.center.y < -1'000'000 ||
            v.center.y > 1'000'000) {
            bad(v.id, "invalid via radii, identity, or ordered endpoints");
            return r;
        }
        vias.emplace(v.id, &v);
    }
    for (const auto& ref : o.evidence_refs)
        if (!ids.contains(ref)) {
            bad(ref, "unresolved evidence reference");
            return r;
        }
    for (const auto& c : o.connections) {
        if (!unique(c.id))
            return r;
        if (!vias.contains(c.via_id) || !layers.contains(c.first_layer) ||
            !layers.contains(c.last_layer) || !finite_positive(c.contribution)) {
            bad(c.id, "invalid connection reference or contribution");
            return r;
        }
    }
    for (const auto& b : o.bridges) {
        if (!unique(b.id))
            return r;
        if (!layers.contains(b.layer) || (b.axis != "x" && b.axis != "y")) {
            bad(b.id, "invalid bridge layer or axis");
            return r;
        }
    }
    if (o.cells.size() != count || o.layer_copper_volumes.size() != l.layers.size()) {
        bad("observation", "missing cell or layer observations");
        return r;
    }
    for (std::size_t a = 0; a < count; ++a)
        if (!std::isfinite(o.cells[a].copper_volume) || o.cells[a].copper_volume < 0) {
            bad("cell/" + std::to_string(a), "nonfinite or negative volume");
            return r;
        }
    for (std::size_t a = 0; a < o.layer_copper_volumes.size(); ++a)
        if (!std::isfinite(o.layer_copper_volumes[a]) || o.layer_copper_volumes[a] < 0) {
            bad(l.layers[a].id, "nonfinite or negative layer volume");
            return r;
        }
    if (count > (r.checks.max_size() - l.layers.size() - 32) / 4) {
        bad("layout", "report size overflow");
        return r;
    }
    // Three mandatory records per cell; fourth only for diagonal geometry.
    r.checks.reserve(count * 3 + l.layers.size() + o.connections.size() + o.bridges.size() + 4);
    emit("input", "layout", Status::pass, 0, "1");
    emit("applicability",
         "layout",
         Status::unverified,
         0,
         "1",
         l.original_layout
             ? "Synthetic evidence only; V&V/solver owe original checker and zero-rule signatures; "
               "V&V/product owe engineering tolerances"
             : "Missing original layout; vendor equivalence applicability cannot be established");
    const auto nx = l.dimensions[0], ny = l.dimensions[1], nz = l.dimensions[2];
    const double scale2 = l.metres_per_dbu * l.metres_per_dbu, scale3 = scale2 * l.metres_per_dbu;
    if (!finite_positive(scale3)) {
        bad("layout", "physical unit conversion overflow or underflow");
        return r;
    }
    std::vector<detail::Q> layer_exact(l.layers.size());
    std::vector<double> layer_annular(l.layers.size());
    std::vector<bool> layer_known(l.layers.size(), l.original_layout);
    const double kd = materials.at("dielectric"), kc = materials.at("copper");
    try {
        for (std::size_t j = 0; j < ny; ++j)
            for (std::size_t i = 0; i < nx; ++i) {
                std::vector<detail::Area> areas;
                areas.reserve(l.layers.size());
                for (std::size_t a = 0; a < l.layers.size(); ++a) {
                    auto ar = detail::area(l, a, l.x[i], l.x[i + 1], l.y[j], l.y[j + 1]);
                    areas.push_back(ar);
                    const auto dz =
                        std::max<std::int64_t>(0,
                                               std::min(l.layers[a].top, l.z.back()) -
                                                   std::max(l.layers[a].bottom, l.z.front()));
                    layer_exact[a] = layer_exact[a] + ar.planar * detail::Q(dz);
                    layer_annular[a] += ar.annular * static_cast<double>(dz);
                    layer_known[a] = layer_known[a] && ar.known;
                }
                for (std::size_t k = 0; k < nz; ++k) {
                    detail::Q exact;
                    double annular = 0;
                    bool known = l.original_layout, diagonal = false;
                    for (std::size_t a = 0; a < l.layers.size(); ++a) {
                        const auto dz =
                            std::max<std::int64_t>(0,
                                                   std::min(l.layers[a].top, l.z[k + 1]) -
                                                       std::max(l.layers[a].bottom, l.z[k]));
                        if (!dz)
                            continue;
                        exact = exact + areas[a].planar * detail::Q(dz);
                        annular += areas[a].annular * static_cast<double>(dz);
                        known = known && areas[a].known;
                        diagonal = diagonal || areas[a].diagonal;
                    }
                    const double reference = (exact.real() + annular) * scale3;
                    if (!std::isfinite(reference))
                        throw std::overflow_error("reference volume overflow");
                    const auto index = cell_index(i, j, k, nx, ny, nz);
                    const auto& c = o.cells[index];
                    const std::string id = "cell/" + std::to_string(index);
                    auto status = volume(c.copper_volume, reference, known);
                    emit("cell_volume",
                         id,
                         status,
                         c.copper_volume,
                         "m^3",
                         status == Status::pass ? ""
                         : status == Status::fail
                             ? "Per-cell copper volume exceeds gate (zero requires exact zero)"
                             : "Missing original layout or unsupported analytic intersection");
                    const double cell_volume = static_cast<double>(l.x[i + 1] - l.x[i]) *
                                               static_cast<double>(l.y[j + 1] - l.y[j]) *
                                               static_cast<double>(l.z[k + 1] - l.z[k]) * scale3;
                    if (!finite_positive(cell_volume))
                        throw std::overflow_error("cell volume overflow or underflow");
                    const double f = reference / cell_volume;
                    bool fractions = true;
                    for (double v : c.fractions)
                        fractions = fractions && std::isfinite(v) && v >= 0 && v <= 1;
                    fractions = fractions && c.fractions[0] + c.fractions[1] == 1;
                    status = !fractions                                         ? Status::fail
                             : !known                                           ? Status::unverified
                             : (c.fractions[1] == f && c.fractions[0] == 1 - f) ? Status::pass
                                                                                : Status::fail;
                    emit("fraction",
                         id,
                         status,
                         c.fractions[1],
                         "1",
                         status == Status::pass ? ""
                         : status == Status::fail
                             ? "Fractions must match geometry and partition unity exactly"
                             : "Geometry reference unavailable");
                    // Bounds derive from independent geometry, never the claimed fractions.
                    const double lower = 1 / ((1 - f) / kd + f / kc), upper = (1 - f) * kd + f * kc;
                    bool tensor = true;
                    const std::size_t components = o.tensor_kind == "scalar" ? 1 : 3;
                    for (std::size_t a = 0; a < components; ++a) {
                        double v = c.conductivity[a];
                        tensor =
                            tensor && finite_positive(v) && (!known || (v >= lower && v <= upper));
                    }
                    status = !tensor ? Status::fail : known ? Status::pass : Status::unverified;
                    emit("tensor",
                         id,
                         status,
                         c.conductivity[0],
                         "W/(m*K)",
                         status == Status::pass   ? ""
                         : status == Status::fail ? "Eigenvalue must be positive finite and within "
                                                    "inclusive Wiener bounds"
                                                  : "Independent fractions unavailable");
                    if (diagonal && o.tensor_kind == "diag3")
                        emit("directionality",
                             id,
                             Status::unverified,
                             0,
                             "1",
                             "diag3 cannot express signed oblique heat flux; local reference or "
                             "tensor upgrade required");
                }
            }
        for (std::size_t a = 0; a < l.layers.size(); ++a) {
            auto status = volume(o.layer_copper_volumes[a],
                                 (layer_exact[a].real() + layer_annular[a]) * scale3,
                                 layer_known[a]);
            emit("layer_volume",
                 l.layers[a].id,
                 status,
                 o.layer_copper_volumes[a],
                 "m^3",
                 status == Status::pass   ? ""
                 : status == Status::fail ? "Per-layer volume exceeds gate"
                                          : "Independent analytic layer reference unavailable");
        }
        std::map<std::string, std::size_t> contributions;
        for (const auto& c : o.connections)
            ++contributions[c.via_id];
        for (const auto& v : l.vias)
            if (!contributions.contains(v.id))
                emit("connection", v.id, Status::fail, 0, "1", "Missing physical via contribution");
        for (const auto& c : o.connections) {
            const auto& v = *vias.at(c.via_id);
            const double expected =
                std::numbers::pi *
                (static_cast<double>(v.outer_radius) * static_cast<double>(v.outer_radius) -
                 static_cast<double>(v.inner_radius) * static_cast<double>(v.inner_radius)) *
                scale2;
            auto first = detail::contact(l, v, v.first_layer),
                 last = detail::contact(l, v, v.last_layer);
            const bool failure = contributions[c.via_id] != 1 || c.first_layer != v.first_layer ||
                                 c.last_layer != v.last_layer ||
                                 volume(c.contribution, expected, true) == Status::fail ||
                                 (first && !*first) || (last && !*last);
            auto status = failure ? Status::fail
                          : (!l.original_layout || !l.connectivity_evidence || !first || !last)
                              ? Status::unverified
                              : Status::pass;
            emit("connection",
                 c.id,
                 status,
                 c.contribution / expected,
                 "1",
                 status == Status::pass   ? ""
                 : status == Status::fail ? "Duplicate contribution, false/reversed span, missing "
                                            "contact, or incorrect annular area"
                                          : "Independent endpoint contact evidence unavailable");
        }
        for (const auto& b : o.bridges) {
            auto span = detail::spanning(l, b);
            auto status = span && *span != b.spanning ? Status::fail
                          : (!l.original_layout || !l.connectivity_evidence || !span)
                              ? Status::unverified
                              : Status::pass;
            emit("connectivity",
                 b.id,
                 status,
                 b.spanning ? 1 : 0,
                 "1",
                 status == Status::pass ? ""
                 : status == Status::fail
                     ? "Geometry-contact graph contradicts claimed bridge"
                     : "Original layout or independent connectivity evidence missing");
        }
    } catch (const std::exception& e) {
        bad("layout", e.what());
    }
    return r;
}
} // namespace screen_mapping_gate
