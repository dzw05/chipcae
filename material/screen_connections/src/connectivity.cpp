#include <algorithm>
#include <chipcae/material/screen_connections/v1.hpp>
#include <cmath>
#include <limits>
#include <set>

namespace chipcae::material::screen_connections {
namespace {
// Sweep the x slabs, merging y intervals. This does not use the test's rectangular
// partition quadrature and preserves holes represented by disjoint rectangles.
double area(const std::vector<RectV1>& rectangles, RectV1 cell) {
    std::vector<double> xs{cell.x0, cell.x1};
    for (auto r : rectangles) {
        xs.push_back(std::clamp(r.x0, cell.x0, cell.x1));
        xs.push_back(std::clamp(r.x1, cell.x0, cell.x1));
    }
    std::sort(xs.begin(), xs.end());
    double result = 0;
    for (std::size_t i = 1; i < xs.size(); ++i) {
        if (xs[i] <= xs[i - 1])
            continue;
        std::vector<std::pair<double, double>> intervals;
        for (auto r : rectangles)
            if (r.x0 < xs[i] && r.x1 > xs[i - 1]) {
                double lo = std::max(r.y0, cell.y0), hi = std::min(r.y1, cell.y1);
                if (hi > lo)
                    intervals.emplace_back(lo, hi);
            }
        std::sort(intervals.begin(), intervals.end());
        double height = 0, end = cell.y0;
        for (auto [lo, hi] : intervals) {
            height += std::max(0.0, hi - std::max(lo, end));
            end = std::max(end, hi);
        }
        result += (xs[i] - xs[i - 1]) * height;
    }
    return result;
}
// Integrate the difference directly, without subtracting rounded union areas.
double
difference(const std::vector<RectV1>& copper, const std::vector<RectV1>& projected, RectV1 cell) {
    std::vector<double> xs{cell.x0, cell.x1}, ys{cell.y0, cell.y1};
    for (const auto* rectangles : {&copper, &projected})
        for (auto r : *rectangles) {
            xs.push_back(std::clamp(r.x0, cell.x0, cell.x1));
            xs.push_back(std::clamp(r.x1, cell.x0, cell.x1));
            ys.push_back(std::clamp(r.y0, cell.y0, cell.y1));
            ys.push_back(std::clamp(r.y1, cell.y0, cell.y1));
        }
    std::sort(xs.begin(), xs.end());
    std::sort(ys.begin(), ys.end());
    double result = 0;
    for (std::size_t i = 1; i < xs.size(); ++i)
        for (std::size_t j = 1; j < ys.size(); ++j) {
            if (xs[i] <= xs[i - 1] || ys[j] <= ys[j - 1])
                continue;
            auto covers = [&](const auto& rectangles) {
                return std::any_of(rectangles.begin(), rectangles.end(), [&](auto r) {
                    return r.x0 < xs[i] && r.x1 > xs[i - 1] && r.y0 < ys[j] && r.y1 > ys[j - 1];
                });
            };
            if (covers(copper) && !covers(projected))
                result += (xs[i] - xs[i - 1]) * (ys[j] - ys[j - 1]);
        }
    return result;
}
// Conservatively prove one connected copper component inside the synthetic domain.
// Edge contact joins rectangles; a point contact cannot carry finite conductance.
bool connected(const std::vector<RectV1>& copper, RectV1 domain) {
    std::vector<RectV1> clipped;
    for (auto r : copper) {
        r = {std::max(domain.x0, r.x0),
             std::max(domain.y0, r.y0),
             std::min(domain.x1, r.x1),
             std::min(domain.y1, r.y1)};
        if (r.x0 < r.x1 && r.y0 < r.y1)
            clipped.push_back(r);
    }
    if (clipped.empty())
        return false;
    std::vector<bool> seen(clipped.size(), false);
    seen[0] = true;
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t i = 0; i < clipped.size(); ++i)
            if (seen[i])
                for (std::size_t j = 0; j < clipped.size(); ++j) {
                    const auto a = clipped[i], b = clipped[j];
                    const double dx = std::min(a.x1, b.x1) - std::max(a.x0, b.x0);
                    const double dy = std::min(a.y1, b.y1) - std::max(a.y0, b.y0);
                    if (!seen[j] && dx >= 0 && dy >= 0 && (dx > 0 || dy > 0)) {
                        seen[j] = true;
                        changed = true;
                    }
                }
    }
    return std::all_of(seen.begin(), seen.end(), [](bool v) { return v; });
}
bool valid(RectV1 r) {
    return std::isfinite(r.x0) && std::isfinite(r.x1) && std::isfinite(r.y0) &&
           std::isfinite(r.y1) && r.x1 > r.x0 && r.y1 > r.y0;
}
} // namespace
ResultV1 assess_v1(const InputV1& in) {
    ResultV1 out;
    auto reject = [&](const char* message) {
        out.error = message;
        return out;
    };
    if (!valid(in.domain))
        return reject("invalid rectangular domain");
    if (!std::isfinite(in.model.dbu_m) || in.model.dbu_m <= 0 || !std::isfinite(in.volume) ||
        in.volume < 0 || !std::isfinite(in.length) || in.length <= 0 ||
        !std::isfinite(in.conductivity) || in.conductivity <= 0)
        return reject("invalid physical scalar");
    if (in.projection_version != "projection/1")
        return reject("projection version");
    if (in.model.layers.size() < 2 || in.features.empty() || in.block_ids.empty())
        return reject("missing geometry");
    if (!std::is_sorted(in.block_ids.begin(), in.block_ids.end()) ||
        std::adjacent_find(in.block_ids.begin(), in.block_ids.end()) != in.block_ids.end())
        return reject("block order");
    std::set<std::string> layers, identities, via_ids;
    for (const auto& l : in.model.layers)
        if (l.name.empty() || !layers.insert(l.name).second || l.material.empty() ||
            !std::isfinite(l.thickness_m) || l.thickness_m <= 0)
            return reject("invalid layer");
    for (const auto& v : in.model.vias) {
        auto find = [&](const std::string& name) {
            return std::find_if(in.model.layers.begin(), in.model.layers.end(), [&](const auto& l) {
                return l.name == name;
            });
        };
        auto first = find(v.start_layer), last = find(v.end_layer);
        if (first == in.model.layers.end() || last == in.model.layers.end() || first >= last)
            return reject("invalid via interval");
        std::vector<std::size_t> expected;
        for (auto layer = first + 1; layer < last; ++layer)
            if (!layer->copper)
                expected.push_back(static_cast<std::size_t>(layer - in.model.layers.begin()));
        if (v.dielectric_layers != expected)
            return reject("invalid via dielectric interval");
        if (v.id.empty() || !via_ids.insert(v.id).second)
            return reject("invalid via identity");
    }
    const auto nz = in.model.layers.size() - 1;
    if (in.nx == 0 || in.ny == 0 ||
        static_cast<std::size_t>(in.nx) > std::numeric_limits<std::size_t>::max() / in.ny / nz)
        return reject("cell count overflow");
    const auto count = static_cast<std::size_t>(in.nx) * in.ny * nz;
    if (count > out.cell_volumes.max_size())
        return reject("cell count exceeds vector capacity");
    for (auto r : in.projected)
        if (!valid(r))
            return reject("invalid projected rectangle");
    for (const auto& f : in.features) {
        if (f.id.empty() || !identities.insert(f.id).second)
            return reject("duplicate identity");
        if (f.first >= f.last || f.last > nz)
            return reject("invalid feature interval");
        for (auto r : f.copper)
            if (!valid(r))
                return reject("invalid conductor rectangle");
    }
    std::optional<std::pair<std::size_t, std::size_t>> interval;
    std::vector<bool> proven_features;
    for (const auto& f : in.features) {
        const auto via = std::find_if(in.model.vias.begin(),
                                      in.model.vias.end(),
                                      [&](const auto& v) { return v.id == f.id; });
        const auto source = via == in.model.vias.end()
                                ? std::string{}
                                : via->id + "/" + via->padstack + "/" +
                                      std::to_string(via->parse_index) + "/" + via->plating_source +
                                      "/" + via->plating_reference;
        if (out.source.empty() && !source.empty())
            out.source = source;
        const bool proof = f.lower_contact.value_or(false) && f.upper_contact.value_or(false) &&
                           connected(f.copper, in.domain);
        proven_features.push_back(proof);
        if (proof) {
            if (via == in.model.vias.end() || via->padstack.empty() ||
                via->plating_source.empty() || via->plating_reference.empty())
                return reject("missing connection source");
            if (via->start_layer != in.model.layers[f.first].name ||
                via->end_layer != in.model.layers[f.last].name)
                return reject("connection interval mismatch");

            const auto span = std::make_pair(f.first, f.last);
            if (interval && *interval != span)
                return reject("unsupported differing connection intervals");
            interval = span;
        }
    }
    out.through_area.resize(nz);
    out.residual_area.resize(nz);
    out.added_area.resize(nz);
    out.cell_volumes.resize(count);
    const auto domain = in.domain;
    for (std::size_t k = 0; k < nz; ++k) {
        std::vector<RectV1> all, proven;
        for (std::size_t index = 0; index < in.features.size(); ++index) {
            const auto& f = in.features[index];
            if (k < f.first || k >= f.last)
                continue;
            all.insert(all.end(), f.copper.begin(), f.copper.end());
            if (proven_features[index]) {
                proven.insert(proven.end(), f.copper.begin(), f.copper.end());
                if (k == f.first && area(f.copper, domain) > 0) {
                    out.connections.push_back(f.id);
                    const auto via = std::find_if(in.model.vias.begin(),
                                                  in.model.vias.end(),
                                                  [&](const auto& v) { return v.id == f.id; });
                    out.connection_sources.push_back(
                        via->id + "/" + via->padstack + "/" + std::to_string(via->parse_index) +
                        "/" + via->plating_source + "/" + via->plating_reference);
                }
            }
        }
        const double through = area(proven, domain);
        out.through_area[k] = through;
        out.residual_area[k] = difference(all, proven, domain);
        out.added_area[k] = difference(proven, in.projected, domain);
        for (unsigned i = 0; i < in.nx; ++i)
            for (unsigned j = 0; j < in.ny; ++j) {
                auto& volume = out.cell_volumes[(static_cast<std::size_t>(i) * in.ny + j) * nz + k];
                volume = area(all,
                              {domain.x0 + (domain.x1 - domain.x0) * i / in.nx,
                               domain.y0 + (domain.y1 - domain.y0) * j / in.ny,
                               domain.x0 + (domain.x1 - domain.x0) * (i + 1) / in.nx,
                               domain.y0 + (domain.y1 - domain.y0) * (j + 1) / in.ny}) *
                         in.model.layers[k].thickness_m;
                if (!std::isfinite(volume))
                    return reject("cell volume overflow");
            }
    }
    if (!out.connections.empty()) {
        // Supported parallel branches share both endpoints and the supplied length.
        // Split exponents so neither multiplication nor division loses a representable result.
        const double through = *std::max_element(out.through_area.begin(), out.through_area.end());
        // Preserve the existing rejection contract for an overflowing physical numerator.
        if (through > 1 && in.conductivity > std::numeric_limits<double>::max() / through)
            return reject("conductance overflow");
        int conductivity_exp = 0, area_exp = 0, length_exp = 0;
        const double conductivity_fraction = std::frexp(in.conductivity, &conductivity_exp);
        const double area_fraction = std::frexp(through, &area_exp);
        const double length_fraction = std::frexp(in.length, &length_exp);
        const double conductance =
            std::scalbn(conductivity_fraction * area_fraction / length_fraction,
                        conductivity_exp + area_exp - length_exp);
        if (!std::isfinite(conductance))
            return reject("conductance overflow");
        if (through > 0 && conductance == 0)
            return reject("conductance underflow");
        out.conductance = conductance;
    }
    out.accepted = true;
    out.mapping = in.known_violation ? "FAIL" : "UNVERIFIED";
    out.discretization = out.equivalence = "UNVERIFIED";
    out.owner = "Zhiwei";
    out.criterion = "checker-lock.md:62-65,113; missing formal integration and double signature";
    return out;
}
} // namespace chipcae::material::screen_connections
