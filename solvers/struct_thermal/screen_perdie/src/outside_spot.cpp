#include "detail.hpp"

namespace chipcae::solvers::struct_thermal::screen_perdie::v1::detail {
void outside_spot(const Field& f, Die& die) {
    if (die.source->active.empty()) {
        die.outside_volume = die.volume;
        die.outside = die.peak;
        return;
    }
    std::vector<Rect> spots, clipped;
    for (const auto& s : die.source->active) {
        auto rect = s.rect_um;
        for (auto& x : rect)
            x *= 1e-6;
        spots.push_back(rect);
    }
    std::vector<double> xs, ys;
    auto order = [](auto& edges) {
        std::ranges::sort(edges);
        edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    };
    double correction = 0;
    // Part order is canonical, independent of the binding's membership list.
    for (const Part& p : f.parts) {
        if (p.region != die.region->id)
            continue;
        xs = {p.lo_m[0], p.hi_m[0]};
        ys = {p.lo_m[1], p.hi_m[1]};
        clipped.clear();
        for (auto s : spots) {
            for (Id d = 0; d < 2; ++d) {
                s[d] = std::max(s[d], p.lo_m[d]);
                s[d + 2] = std::min(s[d + 2], p.hi_m[d]);
            }
            if (!(s[0] < s[2] && s[1] < s[3]))
                continue;
            clipped.push_back(s);
            xs.insert(xs.end(), {s[0], s[2]});
            ys.insert(ys.end(), {s[1], s[3]});
        }
        order(xs);
        order(ys);
        for (Id i = 1; i < xs.size(); ++i)
            for (Id j = 1; j < ys.size(); ++j) {
                const double x0 = xs[i - 1], y0 = ys[j - 1], x1 = xs[i], y1 = ys[j];
                if (std::ranges::any_of(clipped, [&](const Rect& s) {
                        return s[0] <= x0 && x1 <= s[2] && s[1] <= y0 && y1 <= s[3];
                    }))
                    continue;
                const double volume = (x1 - x0) * (y1 - y0) * (p.hi_m[2] - p.lo_m[2]);
                if (!(volume > 0) || !std::isfinite(volume))
                    invalid("/outside_spot", "invalid remainder volume");
                const double y = volume - correction;
                const double sum = die.outside_volume + y;
                correction = (sum - die.outside_volume) - y;
                die.outside_volume = sum;
                die.outside.consider(f,
                                     {p.cv_id,
                                      {std::midpoint(x0, x1),
                                       std::midpoint(y0, y1),
                                       std::midpoint(p.lo_m[2], p.hi_m[2])}});
            }
    }
    if (!std::isfinite(die.outside_volume))
        invalid("/outside_spot", "volume overflow");
}
} // namespace chipcae::solvers::struct_thermal::screen_perdie::v1::detail
