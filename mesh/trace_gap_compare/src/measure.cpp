#include "model.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace gap {
Ranking
compare_revisions(Reference before, Reference after, double method_before, double method_after) {
    auto order = [](double delta) -> std::string_view {
        if (!std::isfinite(delta))
            return "unresolved";
        if (std::abs(delta) <= 1e-10)
            return "tie";
        return delta > 0 ? "higher" : "lower";
    };
    auto complete = [](Reference r) {
        return r.initial && r.mid && std::isfinite(*r.initial) && std::isfinite(*r.mid);
    };
    Ranking result{"unresolved", order(method_after - method_before), "unresolved", "UNVERIFIED"};
    if (complete(before) && complete(after)) {
        const double delta = after.fine - before.fine;
        const double drift =
            std::abs(after.fine - *after.mid) + std::abs(before.fine - *before.mid);
        if (!(drift > 0 && std::abs(delta) <= drift))
            result.reference_order = order(delta);
    }
    auto strict = [](std::string_view s) { return s == "higher" || s == "lower"; };
    if (strict(result.reference_order) && strict(result.method_order))
        result.reversal = result.reference_order == result.method_order ? "no" : "yes";
    return result;
}

// Grid and field have already been permuted to solver coordinates. All prescribed planes
// are exact faces or cell centres. Never extrapolate a coarse section from a local window.
std::array<double, 2> measure_sections(const Fixture& c,
                                       const Grid& g,
                                       const st::Field& rise,
                                       const std::array<long double, 2>& face_integrals) {
    auto& [x, y, z] = g.faces;
    auto [nx, ny, nz] = g.shape();
    std::array<double, 2> out{};
    for (int s = 0; s < 2; ++s) {
        int plane = c.sections[s];
        long double sum = face_integrals[s];
        if (!std::binary_search(z.begin(), z.end(), plane)) {
            int k = 0;
            while (k < nz && z[k] + z[k + 1] != 2 * plane)
                ++k;
            if (k == nz)
                throw std::runtime_error("section is neither a face nor a cell centre");
            for (int i = 0; i < nx; ++i)
                for (int j = 0; j < ny; ++j)
                    sum += rise[g.id({i, j, k})] * (x[i + 1] - x[i]) * (y[j + 1] - y[j]);
        }
        out[s] = c.cold + double(sum / (x.back() * y.back()));
    }
    return out;
}
} // namespace gap

namespace gap {
Index Grid::shape() const {
    Index n{};
    for (int d = 0; d < 3; ++d)
        n[d] = static_cast<int>(faces[d].size()) - 1;
    return n;
}
std::size_t Grid::size() const {
    auto [x, y, z] = shape();
    return std::size_t(x) * y * z;
}
std::size_t Grid::id(Index p) const {
    auto n = shape();
    return (std::size_t(p[0]) * n[1] + p[1]) * n[2] + p[2];
}
st::Field Grid::metres(int axis, double dbu) const {
    st::Field v;
    for (int f : faces[axis])
        v.push_back(f * dbu);
    return v;
}
Grid make_grid(const Fixture& c, Index pitch, bool fit_gap) {
    Grid g;
    for (int d = 0; d < 3; ++d) {
        if (pitch[d] <= 0 || c.extent[d] % pitch[d] != 0)
            throw std::runtime_error("invalid fixture pitch");
        for (int f = 0; f <= c.extent[d]; f += pitch[d])
            g.faces[d].push_back(f);
    }
    if (fit_gap && c.gap[1] > c.gap[0]) {
        auto& x = g.faces[0];
        for (int f : c.gap)
            x.insert(std::lower_bound(x.begin(), x.end(), f), f);
        x.erase(std::unique(x.begin(), x.end()), x.end());
    }
    if (g.size() > st::default_max_cells)
        throw std::runtime_error("thermal cell budget exceeded");
    return g;
}
} // namespace gap
