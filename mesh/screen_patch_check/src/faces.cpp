#include "check.hpp"

#include <map>
#include <set>

namespace chipcae::mesh::screen_patch_check::v1 {
namespace {
template <class R>
double area(const R& r) {
    double a = finite(double(r[2] - r[0]) * (r[3] - r[1]));
    require(a > 0, "nonpositive area");
    return a;
}
template <class R>
void partition(Check& check,
               const std::string& id,
               const R& parent,
               const std::vector<R>& pieces,
               double factor) {
    using T = typename R::value_type;
    std::set<T> u{parent[0], parent[2]}, w{parent[1], parent[3]};
    double sum = 0;
    for (const auto& p : pieces) {
        sum = finite(sum + area(p) * factor);
        if (p[0] < parent[0] || p[1] < parent[1] || p[2] > parent[2] || p[3] > parent[3])
            check.row(id + "/outside", array(parent), array(p), false, "outside parent");
        u.insert(p[0]);
        u.insert(p[2]);
        w.insert(p[1]);
        w.insert(p[3]);
    }
    for (auto i = u.begin(); std::next(i) != u.end(); ++i)
        for (auto j = w.begin(); std::next(j) != w.end(); ++j) {
            if (*i < parent[0] || *i >= parent[2] || *j < parent[1] || *j >= parent[3])
                continue;
            int count = 0;
            for (const auto& p : pieces)
                if (p[0] <= *i && p[1] <= *j && p[2] > *i && p[3] > *j)
                    ++count;
            if (count != 1)
                check.row(id + "/region",
                          1,
                          count,
                          false,
                          count ? "overlap" : "gap",
                          "count",
                          Json::array({*i, *j, *std::next(i), *std::next(j)}));
        }
    check.numeric(id + "/area", area(parent) * factor, sum, "m2", array(parent));
}
void explicit_area(const Json& x, Check& check) {
    if (!x.contains("coarse_face"))
        return;
    using R = std::array<double, 4>;
    auto rectangle = [](const Json& face) {
        R r{};
        for (int i = 0; i < 4; ++i)
            r[i] = number(face.at("rectangle")[i]);
        return r;
    };
    const auto& parent = x.at("coarse_face");
    auto r = rectangle(parent);
    check.numeric("coarse", number(parent.at("area")), area(r), "m2", array(r));
    std::vector<R> pieces;
    std::set<Index> ids;
    for (const auto& child : x.at("fine_faces").array_range()) {
        auto index = integer(child.at("face_id"));
        auto id = "child/" + std::to_string(index);
        if (!ids.insert(index).second)
            check.row(id, 1, 2, false, "duplicate child");
        auto p = rectangle(child);
        pieces.push_back(p);
        check.numeric(id, number(x.at("reference").at("child_area")), area(p), "m2", array(p));
    }
    partition(check, "coarse", r, pieces, 1);
}
Rect projection(const Cell& c, int d) {
    Rect r{};
    int i = 0;
    for (int k = 0; k < 6; ++k)
        if (k % 3 != d)
            r[i++] = c.region.box[k];
    return r;
}
struct Side {
    std::vector<Rect> pieces;
    double sum = 0;
    Json children = Json::array();
};
using FaceKey = std::tuple<int, Index, Rect, Index, Index>;
using Plane = std::pair<int, Index>;
using SideKey = std::tuple<Index, int, int>;
using Cells = std::map<Index, const Cell*>;

std::set<FaceKey> expected_faces(const InputV1& v) {
    std::map<Plane, std::vector<const Cell*>> lower;
    for (const auto& c : v.cells)
        for (int d = 0; d < 3; ++d)
            lower[{d, c.region.box[d]}].push_back(&c);
    std::set<FaceKey> result;
    for (const auto& c : v.cells)
        for (int d = 0; d < 3; ++d) {
            const auto& b = c.region.box;
            Rect r = projection(c, d);
            if (b[d] == v.domain[d])
                result.emplace(d, b[d], r, c.id, -1);
            if (b[d + 3] == v.domain[d + 3])
                result.emplace(d, b[d + 3], r, c.id, -1);
            for (auto other : lower[{d, b[d + 3]}]) {
                auto p = projection(*other, d);
                Rect common{std::max(r[0], p[0]),
                            std::max(r[1], p[1]),
                            std::min(r[2], p[2]),
                            std::min(r[3], p[3])};
                if (common[0] < common[2] && common[1] < common[3])
                    result.emplace(d, b[d + 3], common, c.id, other->id);
            }
        }
    return result;
}
// Evaluate T on the normal through this cell's own center. A coarse center
// and its fine neighbours need different tangential coordinates.
double recover(const InputV1& v, const Cell& c, int d, Index plane, double a) {
    Vec p = center(v, c);
    auto distance = std::abs(p[d] - plane * v.scale);
    require(distance > 0, "invalid half cell distance");
    p[d] = plane * v.scale;
    double g = finite(v.k[d] * a / distance);
    return finite(g * (c.temperature - field(v, p)));
}
} // namespace
void faces(const InputV1& v, Check& transition, Check& conservation, Check& linear, bool exact) {
    explicit_area(v.document, transition);
    auto expected = expected_faces(v);
    const auto& ref = v.document.at("reference");
    Cells cells;
    std::map<SideKey, Side> sides;
    std::map<Index, double> balance;
    for (const auto& c : v.cells)
        cells.emplace(c.id, &c);
    const double factor = finite(v.scale * v.scale);
    require(factor > 0, "area scale underflow");
    for (const auto& f : v.faces) {
        int d = f.axis;
        std::string id = "face/" + std::to_string(f.id);
        int sign = f.plane == v.domain[d] ? -1 : 1;
        std::array<int, 3> normal{};
        normal[d] = sign;
        auto detail = Json::array({d, f.plane, array(f.rect), f.left, f.right, array(f.normal)});
        if (!expected.erase({d, f.plane, f.rect, f.left, f.right})) {
            for (auto check : {&transition, &conservation})
                check->row(id, 1, 0, false, "unexpected face or adjacency", "count", detail);
            continue;
        }
        if (normal != f.normal)
            conservation.row(id + "/normal", array(normal), array(f.normal), false, "wrong normal");
        auto a = finite(area(f.rect) * factor);
        double q = finite(-v.k[d] * v.b[d]);
        double flux = finite(sign * q * a);
        if (ref.contains("fluxes"))
            linear.numeric(id + "/analytic",
                           number(ref.at("fluxes").at(static_cast<std::size_t>(f.id))),
                           flux,
                           "W",
                           detail,
                           exact);
        linear.numeric(id, flux, f.flux, "W", detail, exact);
        auto record = [&](Index cell, int direction, double flow) {
            auto& side = sides[{cell, d, direction}];
            side.pieces.push_back(f.rect);
            side.sum = finite(side.sum + flow);
            side.children.push_back(Json::array({f.id, a, flow}));
            balance[cell] = finite(balance[cell] + flow);
        };
        double left = recover(v, *cells.at(f.left), d, f.plane, a);
        record(f.left, sign, f.flux);
        conservation.numeric(id + "/left", left, f.flux, "W", detail, exact);
        if (f.right >= 0) {
            double right = recover(v, *cells.at(f.right), d, f.plane, a);
            record(f.right, -sign, right);
            conservation.numeric(id + "/jump",
                                 0,
                                 finite(left + right),
                                 "W",
                                 Json::array({left, right, f.left, f.right}),
                                 exact);
        }
    }
    for (const auto& [axis, plane, r, l, h] : expected) {
        for (auto check : {&transition, &conservation})
            check->row("missing face",
                       1,
                       0,
                       false,
                       "missing face",
                       "count",
                       Json::array({axis, plane, array(r), l, h}));
    }
    for (const auto& c : v.cells) {
        auto cid = std::to_string(c.id);
        for (int d = 0; d < 3; ++d)
            for (int sign : {-1, 1}) {
                auto& side = sides[{c.id, d, sign}];
                auto rect = projection(c, d);
                if (side.pieces.size() == 1 && side.pieces.front() == rect)
                    continue;
                std::string id =
                    "parent/" + cid + "/" + std::to_string(d) + "/" + std::to_string(sign);
                partition(transition, id, rect, side.pieces, factor);
                conservation.numeric(id,
                                     -v.k[d] * v.b[d] * sign * area(rect) * factor,
                                     side.sum,
                                     "W",
                                     std::move(side.children),
                                     exact);
            }
        conservation.numeric("balance/" + cid, 0, balance[c.id], "W", nullptr, exact);
    }
    if (transition.rows.empty())
        transition.row("adjacency", v.faces.size(), v.faces.size(), true, "");
}
} // namespace chipcae::mesh::screen_patch_check::v1
