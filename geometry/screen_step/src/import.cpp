#include "validation.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <tuple>
namespace chipcae::screen_step {
std::string encode_f8(const std::vector<double>& v) {
    return std::string(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(double));
}
std::vector<double> decode_f8(const std::string& s) {
    if (s.size() % sizeof(double))
        return {};
    std::vector<double> v(s.size() / sizeof(double));
    if (!s.empty())
        std::memcpy(v.data(), s.data(), s.size());
    return v;
}
ResultV1 resolve_materials(const ImportRequestV1& r) {
    std::string reason;
    return resolve_materials_checked(r, reason);
}
ResultV1 resolve_materials_checked(const ImportRequestV1& r, std::string& reason) {
    reason.clear();
    const auto bad = [] { return ResultV1{"INPUT_INVALID", {}, {}, false}; };
    if (!r.material_evidence || r.placed.empty() || r.layers.empty() || r.materials.empty())
        return bad();
    auto unique = [](const auto& v) {
        std::set<std::string> s;
        for (const auto& x : v)
            if (x.empty() || !s.insert(x).second)
                return false;
        return true;
    };
    if (!unique(r.layers) || !unique(r.materials))
        return bad();
    std::size_t product = 1;
    for (const auto& a : r.axes_um) {
        if (a.size() < 2)
            return bad();
        if (product >
            static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()) / (a.size() - 1))
            return bad();
        product *= a.size() - 1;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (!std::isfinite(a[i]) || (i && a[i] <= a[i - 1]))
                return bad();
    }
    if (r.layers.size() != r.axes_um[2].size() - 1)
        return bad();
    std::set<std::string> ids;
    double last = 0;
    bool die = false;
    for (const auto& o : r.objects) {
        if (o.id.empty() || !ids.insert(o.id).second || !std::isfinite(o.power) ||
            o.occurrence.empty() ||
            std::find(r.imported.body_names.begin(), r.imported.body_names.end(), o.occurrence) ==
                r.imported.body_names.end())
            return bad();
        auto l = std::find(r.layers.begin(), r.layers.end(), o.layer);
        if (l == r.layers.end() ||
            std::find(r.materials.begin(), r.materials.end(), o.material) == r.materials.end())
            return bad();
        auto k = static_cast<std::size_t>(l - r.layers.begin());
        if (o.bounds_um[4] != r.axes_um[2][k] || o.bounds_um[5] != r.axes_um[2][k + 1])
            return bad();
        double volume = 1;
        for (std::size_t d = 0; d < 3; ++d) {
            double a = o.bounds_um[2 * d], b = o.bounds_um[2 * d + 1];
            if (!std::isfinite(a) || !std::isfinite(b) || b <= a || a < r.axes_um[d].front() ||
                b > r.axes_um[d].back() ||
                !std::binary_search(r.axes_um[d].begin(), r.axes_um[d].end(), a) ||
                !std::binary_search(r.axes_um[d].begin(), r.axes_um[d].end(), b))
                return bad();
            volume *= b - a;
        }
        if (!std::isfinite(volume) || volume <= 0)
            return bad();
        if (o.die)
            die = true;
        else {
            const auto* n = std::get_if<double>(&o.block_id);
            if (!n || !std::isfinite(*n) || *n < 1 || *n > 9007199254740991.0 ||
                std::floor(*n) != *n || *n <= last)
                return bad();
            last = *n;
        }
    }
    std::set<std::string> placed_ids;
    for (const auto& p : r.placed) {
        const auto object = std::find_if(
            r.objects.begin(), r.objects.end(), [&](const auto& o) { return o.id == p.id; });
        if (!placed_ids.insert(p.id).second || object == r.objects.end() ||
            object->material != p.material)
            return bad();
    }
    if (placed_ids != ids)
        return bad();
    if (!die) {
        reason = "missing die";
        return bad();
    }
    for (std::size_t i = 0; i < r.objects.size(); ++i)
        for (std::size_t j = 0; j < i; ++j) {
            bool overlap = true;
            for (std::size_t d = 0; d < 3; ++d)
                overlap &=
                    std::min(r.objects[i].bounds_um[2 * d + 1], r.objects[j].bounds_um[2 * d + 1]) >
                    std::max(r.objects[i].bounds_um[2 * d], r.objects[j].bounds_um[2 * d]);
            if (overlap) {
                reason = "positive overlap";
                return bad();
            }
            // A retained occurrence cannot bind two independent original identities.
            if (r.objects[i].occurrence == r.objects[j].occurrence && r.objects[i].die &&
                r.objects[j].die)
                return bad();
        }
    // Bound work and allocation before building any row or output table.
    if (product > 100000000 || r.axes_um[0].size() > 1000001)
        return bad();
    const auto same_owner = [](const auto& a, const auto& b) {
        return std::tie(a.region, a.material, a.source, a.die) ==
               std::tie(b.region, b.material, b.source, b.die);
    };
    ResultV1 out{"OK", r.objects, {}, false};
    for (std::size_t k = 0; k < r.layers.size(); ++k) {
        std::vector<FinalBlockV1> active;
        for (std::size_t j = 0; j + 1 < r.axes_um[1].size(); ++j) {
            std::vector<FinalBlockV1> row;
            for (std::size_t i = 0; i + 1 < r.axes_um[0].size(); ++i) {
                FinalBlockV1 b;
                b.region = r.layers[k];
                b.material = r.materials.front();
                for (const auto& o : r.objects)
                    if (r.axes_um[0][i] >= o.bounds_um[0] && r.axes_um[0][i] < o.bounds_um[1] &&
                        r.axes_um[1][j] >= o.bounds_um[2] && r.axes_um[1][j] < o.bounds_um[3] &&
                        r.axes_um[2][k] >= o.bounds_um[4] && r.axes_um[2][k] < o.bounds_um[5]) {
                        b.region = o.id;
                        b.material = o.material;
                        b.die = o.die ? o.id : "";
                        b.source =
                            o.die ? -1 : static_cast<std::int64_t>(std::get<double>(o.block_id));
                    }
                b.bounds = {static_cast<std::int64_t>(i),
                            static_cast<std::int64_t>(i + 1),
                            static_cast<std::int64_t>(j),
                            static_cast<std::int64_t>(j + 1),
                            static_cast<std::int64_t>(k),
                            static_cast<std::int64_t>(k + 1)};
                if (!row.empty() && same_owner(row.back(), b))
                    row.back().bounds[1] = b.bounds[1];
                else
                    row.push_back(b);
            }
            for (auto& b : row) {
                auto it = std::find_if(active.begin(), active.end(), [&](const auto& a) {
                    return same_owner(a, b) && a.bounds[0] == b.bounds[0] &&
                           a.bounds[1] == b.bounds[1] && a.bounds[3] == b.bounds[2];
                });
                if (it != active.end())
                    it->bounds[3] = b.bounds[3];
                else
                    active.push_back(b);
            }
            if (active.size() > 1000000)
                return bad();
        }
        out.blocks.insert(out.blocks.end(), active.begin(), active.end());
    }
    std::sort(out.blocks.begin(), out.blocks.end(), [](const auto& a, const auto& b) {
        const auto& x = a.bounds;
        const auto& y = b.bounds;
        return std::tie(x[4], x[2], x[0], x[5], x[3], x[1]) <
               std::tie(y[4], y[2], y[0], y[5], y[3], y[1]);
    });
    for (std::size_t i = 0; i < out.blocks.size(); ++i)
        out.blocks[i].id = static_cast<std::int64_t>(i);
    return out;
}
} // namespace chipcae::screen_step
