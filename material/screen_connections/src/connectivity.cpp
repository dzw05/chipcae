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
    std::set<std::string> layers, identities;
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
        if (out.source.empty())
            out.source = v.id + "/" + v.padstack + "/" + std::to_string(v.parse_index) + "/" +
                         v.plating_source + "/" + v.plating_reference;
    }
    const auto nz = in.model.layers.size() - 1;
    if (in.nx == 0 || in.ny == 0 ||
        static_cast<std::size_t>(in.nx) > std::numeric_limits<std::size_t>::max() / in.ny / nz)
        return reject("cell count overflow");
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
    out.through_area.resize(nz);
    out.residual_area.resize(nz);
    out.added_area.resize(nz);
    out.cell_volumes.resize(static_cast<std::size_t>(in.nx) * in.ny * nz);
    const RectV1 domain{0, 0, 2, 2};
    for (std::size_t k = 0; k < nz; ++k) {
        std::vector<RectV1> all, proven;
        for (const auto& f : in.features) {
            if (k < f.first || k >= f.last)
                continue;
            all.insert(all.end(), f.copper.begin(), f.copper.end());
            if (f.lower_contact.value_or(false) && f.upper_contact.value_or(false)) {
                proven.insert(proven.end(), f.copper.begin(), f.copper.end());
                if (k == f.first && area(f.copper, domain) > 0)
                    out.connections.push_back(f.id);
            }
        }
        const double total = area(all, domain), through = area(proven, domain);
        auto combined = proven;
        combined.insert(combined.end(), in.projected.begin(), in.projected.end());
        out.through_area[k] = through;
        out.residual_area[k] = total - through;
        out.added_area[k] = area(combined, domain) - area(in.projected, domain);
        for (unsigned i = 0; i < in.nx; ++i)
            for (unsigned j = 0; j < in.ny; ++j)
                out.cell_volumes[(static_cast<std::size_t>(i) * in.ny + j) * nz + k] =
                    area(all,
                         {2.0 * i / in.nx,
                          2.0 * j / in.ny,
                          2.0 * (i + 1) / in.nx,
                          2.0 * (j + 1) / in.ny}) *
                    in.model.layers[k].thickness_m;
    }
    if (!out.connections.empty()) {
        // Synthetic seam: all branches share the supplied equal length.
        out.conductance = in.conductivity *
                          *std::max_element(out.through_area.begin(), out.through_area.end()) /
                          in.length;
    }
    out.accepted = true;
    out.mapping = in.known_violation ? "FAIL" : "UNVERIFIED";
    out.discretization = out.equivalence = "UNVERIFIED";
    out.owner = "Zhiwei";
    out.criterion = "checker-lock.md:62-65,113; missing formal integration and double signature";
    return out;
}
} // namespace chipcae::material::screen_connections
