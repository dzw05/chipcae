#include "package.hpp"

#include <numeric>
namespace chipcae::io::screen_receipt {
namespace {
using Index = std::array<I, 3>;
using Box = std::array<I, 6>;
struct Region {
    Box box;
    Json layer, die, material;
    I source, id = -1;
};
struct Grid {
    std::array<std::vector<double>, 3> axes;
    Index n;
    I count = 1;
    std::vector<Region> regions;
    std::vector<std::size_t> owner;
    std::map<std::string, V> tensors;
    I id(Index p) const { return (p[1] * n[0] + p[0]) * n[2] + p[2]; }
    Index index(I c) const { return {c / n[2] % n[0], c / n[2] / n[0], c % n[2]}; }
    I at(int d, double um) const {
        auto& a = axes[d];
        auto pos = std::find(a.begin(), a.end(), um / 1e6);
        require(pos != a.end(), "material edge missing from axis");
        return pos - a.begin();
    }
    V position(Index p) const { return {axes[0][p[0]], axes[1][p[1]], axes[2][p[2]]}; }
    V widths(Index p) const {
        V w;
        for (int d = 0; d < 3; ++d)
            w[d] = axes[d][p[d] + 1] - axes[d][p[d]];
        return w;
    }
    V center(Index p) const {
        V m;
        for (int d = 0; d < 3; ++d)
            m[d] = (axes[d][p[d] + 1] + axes[d][p[d]]) / 2;
        return m;
    }
    double half_g(I c, int d, double area) const {
        return area * tensors.at(regions[owner[c]].material.as<std::string>())[d] /
               (widths(index(c))[d] / 2);
    }
    void build(const Json& input, const Json& selection, Package& pkg) {
        auto& t = pkg.data;
        for (int d = 0; d < 3; ++d) {
            std::string key(1, "xyz"[d]);
            auto& a = axes[d];
            a = selection.at("axes_m").at(key).as<std::vector<double>>();
            require(a.size() > 1 && a.front() == 0 &&
                        a.size() - 1 <= static_cast<std::size_t>(1000000 / count),
                    "invalid grid extent");
            n[d] = a.size() - 1;
            count *= n[d];
            for (I j = 0; j <= n[d]; ++j) {
                require(!j || a[j] > a[j - 1], "nonincreasing axis");
                t.f("/struct/" + key + "_m", a[j]);
            }
            if (d < 2)
                require(at(d, input.at("footprint_um").at(d).as<double>()) == n[d], "footprint");
        }
        pkg.dofs = count;
        owner.resize(count);
        double z = 0;
        std::set<Json> layer_ids;
        std::vector<std::pair<Box, std::size_t>> blocks;
        auto original = input.get_value_or<Json>("material_blocks", Json(jsoncons::json_array_arg));
        I previous = 0;
        for (auto& b : original.array_range()) {
            keys(b, {"block_id", "layer_id", "rect_um", "material_id"});
            require(b.at("block_id").is_int64() && b.at("block_id").as<I>() > previous,
                    "block order");
            previous = b.at("block_id").as<I>();
        }
        for (auto& layer : input.at("layers").array_range()) {
            auto layer_id = layer.at("layer_id");
            require(layer_ids.insert(layer_id).second, "duplicate layer");
            I k0 = at(2, z);
            z += layer.at("thickness_um").as<double>();
            I k1 = at(2, z);
            require(k1 > k0, "layer extent");
            auto bg = regions.size();
            regions.push_back(
                {{0, n[0], 0, n[1], k0, k1}, layer_id, nullptr, layer.at("material_id"), 0});
            std::vector<std::size_t> plane(n[0] * n[1], bg);
            auto replace = [&](const Json& object, I source, Json die) {
                if (object.at("layer_id") != layer_id)
                    return;
                auto r = object.at("rect_um").as<std::array<double, 4>>();
                Box box = {at(0, r[0]), at(0, r[2]), at(1, r[1]), at(1, r[3]), k0, k1};
                require(box[1] > box[0] && box[3] > box[2], "empty replacement");
                for (I j = box[2]; j < box[3]; ++j)
                    for (I i = box[0]; i < box[1]; ++i) {
                        auto& slot = plane[j * n[0] + i];
                        if (slot != bg)
                            throw CodecError({"INPUT_INVALID",
                                              layer_id.as<std::string>(),
                                              "/material_blocks",
                                              "overlapping material supports"});
                        slot = regions.size();
                    }
                regions.push_back({box, layer_id, die, object.at("material_id"), source});
            };
            for (auto& b : original.array_range())
                replace(b, b.at("block_id").as<I>(), nullptr);
            for (auto& die : input.at("dies").array_range())
                replace(die, -1, die.at("die_id"));
            std::map<Index, std::size_t> last;
            for (I j = 0; j < n[1]; ++j)
                for (I i = 0; i < n[0];) {
                    auto source = plane[j * n[0] + i];
                    I end = i + 1;
                    while (end < n[0] && plane[j * n[0] + end] == source)
                        ++end;
                    Index key = {i, end, static_cast<I>(source)};
                    if (last.contains(key) && blocks[last[key]].first[3] == j)
                        blocks[last[key]].first[3] = j + 1;
                    else {
                        last[key] = blocks.size();
                        blocks.push_back({{i, end, j, j + 1, k0, k1}, source});
                    }
                    for (I x = i; x < end; ++x)
                        for (I k = k0; k < k1; ++k)
                            owner[id({x, j, k})] = source;
                    i = end;
                }
        }
        require(at(2, z) == n[2] &&
                    regions.size() == layer_ids.size() + original.size() + input.at("dies").size(),
                "unresolved layer");
        std::set<std::size_t> used(owner.begin(), owner.end());
        std::set<std::string> materials;
        for (auto s : used) {
            auto& r = regions[s];
            r.id = pkg.regions.size();
            materials.insert(r.material.as<std::string>());
            auto side =
                r.die.is_null()
                    ? Json("layer/" + r.layer.as<std::string>() + "/" + std::to_string(r.source))
                    : r.die;
            pkg.regions.push_back(Json{jsoncons::json_object_arg,
                                       {{"native_region_id", r.id},
                                        {"layer_id", r.layer},
                                        {"material_id", r.material},
                                        {"material_side", side},
                                        {"die_id", r.die}}});
        }
        std::map<std::string, I> tensor_id;
        for (auto& m : materials) {
            auto& all = input.at("materials");
            auto it = std::find_if(all.array_range().begin(),
                                   all.array_range().end(),
                                   [&](auto& o) { return o.at("material_id") == m; });
            require(it != all.array_range().end(), "unknown material");
            auto& v = tensors[m];
            tensor_id[m] = tensor_id.size();
            bool diag = false;
            if (it->contains("k_W_mK"))
                v.fill(it->at("k_W_mK").as<double>());
            else {
                auto& tensor = it->at("tensor");
                diag = tensor.at("kind") == "diag3";
                if (!diag && tensor.at("kind") != "scalar")
                    throw CodecError({"UNSUPPORTED", m, "/materials", "tensor kind"});
                auto& values = tensor.at("values_W_mK");
                require(values.size() == (diag ? 3 : 1), "tensor shape");
                for (int d = 0; d < 3; ++d)
                    v[d] = values.at(diag ? d : 0).as<double>();
            }
            for (double k : v)
                require(k > 0, "nonpositive tensor");
            t.u("/struct/tensor_kind", diag);
            t.xyz("/struct/tensor_diag_W_mK", v);
        }
        I b = 0;
        for (auto& [bounds, s] : blocks) {
            auto& r = regions[s];
            t.i("/struct/block_id", b++);
            t.i("/struct/block_region", r.id);
            t.i("/struct/block_source_id", r.source);
            t.i("/struct/block_tensor", tensor_id.at(r.material.as<std::string>()));
            for (I a : bounds)
                t.i("/struct/block_bounds", a, 6);
        }
    }
};
void geometry(Package& pkg, const Grid& g, const Tables& supplied) {
    auto& t = pkg.data;
    auto n = g.count;
    auto& x = supplied.get("/eq/x_K", "f8", {pkg.dofs});
    double reference = supplied.get("/eq/reference_K", "f8", {1}).real(0);
    t.f("/eq/reference_K", reference);
    std::string vtk = "/VTKHDF/", data = vtk + "CellData/";
    t.i(vtk + "NumberOfPoints", 8 * n);
    t.i(vtk + "NumberOfCells", n);
    t.i(vtk + "NumberOfConnectivityIds", 8 * n);
    for (I c = 0; c < n; ++c) {
        auto p = g.index(c);
        auto w = g.widths(p), mid = g.center(p);
        auto& r = g.regions[g.owner[c]];
        double volume = w[0] * w[1] * w[2], temperature = x.real(c) + reference;
        require(volume > 0 && temperature > 0, "nonpositive cell volume or absolute temperature");
        Json bounds = Json(jsoncons::json_array_arg);
        for (int d = 0; d < 3; ++d)
            bounds.push_back(
                Json{jsoncons::json_array_arg, {g.axes[d][p[d]], g.axes[d][p[d] + 1]}});
        pkg.cells.push_back(Json{jsoncons::json_object_arg,
                                 {{"cv_id", c},
                                  {"die_id", r.die},
                                  {"native_region_id", r.id},
                                  {"bounds_m", bounds},
                                  {"xyz_m", mid},
                                  {"volume_m3", volume},
                                  {"T_cell_K", temperature}}});
        t.f("/eq/x_K", x.real(c));
        for (auto path : {"/struct/cv_dof", "/struct/dof_cv", "/cv/part_off", "/cv/part"})
            t.i(path, c);
        t.xyz("/cv/centroid_m", mid);
        for (auto prefix : {std::string("/cv/"), data}) {
            t.i(prefix + "native_region_id", r.id);
            t.f(prefix + "volume_m3", volume);
            t.f(prefix + "T_cell_K", temperature);
        }
        t.i(data + "cv_id", c);
        t.i(data + "elem_gid", c);
        t.i(data + "subcell", 0);
        t.i(vtk + "Offsets", 8 * c);
        t.u(vtk + "Types", 12);
        for (int l = 0; l < 8; ++l) {
            int a = l % 4;
            t.xyz(vtk + "Points",
                  g.position({p[0] + (a == 1 || a == 2), p[1] + (a >= 2), p[2] + l / 4}));
            t.i(vtk + "Connectivity", 8 * c + l);
        }
    }
    t.i(vtk + "Offsets", 8 * n);
    t.i("/cv/part_off", n);
}
} // namespace
void sources(Package& pkg,
             const Json& input,
             const Tables& supplied,
             const Json& parts,
             bool structured_method) {
    auto& t = pkg.data;
    auto dies = input.at("dies");
    auto sort = [](Json& a, const char* key) {
        std::sort(a.array_range().begin(), a.array_range().end(), [&](auto& l, auto& r) {
            return l.at(key) < r.at(key);
        });
    };
    sort(dies, "die_id");
    auto& actual = supplied.at("/source/power_W");
    std::vector<double> power(pkg.cells.size()), outside(parts.size());
    std::vector<V> moment(pkg.cells.size());
    I row = 0;
    double input_sum = 0, integrated = 0;
    V geom{}, load{};
    Json records = Json(jsoncons::json_array_arg);
    for (auto& die : dies.array_range()) {
        double background = die.at("power_W").as<double>();
        require(background >= 0, "negative power");
        input_sum += background;
        auto spots = die.at("spots");
        sort(spots, "spot_id");
        auto rect = die.at("rect_um").as<std::array<double, 4>>();
        for (auto& s : spots.array_range()) {
            double p = s.at("power_W").as<double>();
            require(p >= 0, "negative spot");
            background -= p;
            auto r = s.at("rect_um").as<std::array<double, 4>>();
            require(r[0] >= rect[0] && r[1] >= rect[1] && r[2] <= rect[2] && r[3] <= rect[3] &&
                        r[2] > r[0] && r[3] > r[1],
                    "spot bounds");
        }
        require(background >= 0, "negative remainder");
        spots.insert(
            spots.array_range().begin(),
            Json{jsoncons::json_object_arg, {{"spot_id", nullptr}, {"power_W", background}}});
        for (auto& spot : spots.array_range()) {
            bool bg = spot.at("spot_id").is_null();
            double total = 0, vol = 0;
            V gm{}, lm{};
            t.i("/source/off", row);
            for (std::size_t e = 0; e < parts.size(); ++e) {
                auto& part = parts.at(e);
                if (part.at("die_id") != die.at("die_id"))
                    continue;
                auto bounds = part.at("bounds_m").as<std::array<std::array<double, 2>, 3>>();
                auto c = part.at("cv_id").as<std::size_t>();
                if (bg) {
                    auto sub = search_dies(Json{jsoncons::json_object_arg,
                                                {{"dies", Json(jsoncons::json_array_arg, {die})}}},
                                           Json(jsoncons::json_array_arg, {part}));
                    outside[e] = sub.at("dies")[0].at("outside_spot").at("volume_m3").as<double>();
                } else {
                    auto r = spot.at("rect_um").as<std::array<double, 4>>();
                    for (int d = 0; d < 2; ++d) {
                        bounds[d][0] = std::max(bounds[d][0], r[d] / 1e6);
                        bounds[d][1] = std::min(bounds[d][1], r[d + 2] / 1e6);
                    }
                }
                double v = 1;
                V center{};
                for (int d = 0; d < 3; ++d) {
                    v *= std::max(0., bounds[d][1] - bounds[d][0]);
                    center[d] = (bounds[d][0] + bounds[d][1]) / 2;
                }
                if (!(v > 0))
                    continue;
                double p = actual.real(row);
                require(p >= 0, "negative injection");
                // Geometry uses the specified source density, independently
                // of the actual discrete injection supplied by the solver.
                const auto region = bg ? rect : spot.at("rect_um").as<std::array<double, 4>>();
                auto thickness = bounds[2][1] - bounds[2][0];
                {
                    for (auto& layer : input.at("layers").array_range())
                        if (layer.at("layer_id") == die.at("layer_id"))
                            thickness = layer.at("thickness_um").as<double>() / 1e6;
                }
                double source_volume =
                    (region[2] - region[0]) * (region[3] - region[1]) * 1e-12 * thickness;
                V a{}, b{};
                for (int d = 0; d < 3; ++d) {
                    a[d] = (spot.at("power_W").as<double>() / source_volume) * v * center[d];
                    b[d] = structured_method
                               ? p * pkg.cells.at(c).at("xyz_m").at(d).as<double>()
                               : supplied.at("/source/load_moment_Wm").real(3 * row + d);
                    gm[d] += a[d];
                    lm[d] += b[d];
                    geom[d] += a[d];
                    load[d] += b[d];
                    moment.at(c)[d] += b[d];
                }
                power.at(c) += p;
                integrated += p;
                total += p;
                vol += v;
                t.i("/source/part", e);
                t.f("/source/power_W", p);
                t.f("/source/volume_m3", v);
                t.xyz("/source/centroid_m", center);
                t.xyz("/source/geometry_moment_Wm", a);
                t.xyz("/source/load_moment_Wm", b);
                ++row;
            }
            require(vol > 0, "missing source support");
            records.push_back(Json{jsoncons::json_object_arg,
                                   {{"die_id", die.at("die_id")},
                                    {"kind", bg ? "background" : "spot"},
                                    {"spot_id", spot.at("spot_id")},
                                    {"input_W", spot.at("power_W")},
                                    {"integrated_power_W", total},
                                    {"volume_m3", vol},
                                    {"geometry_moment_Wm", gm},
                                    {"load_moment_Wm", lm}}});
        }
    }
    require(input_sum > 0 && static_cast<std::size_t>(row) == actual.size(),
            "empty or extra source rows");
    t.i("/source/off", row);
    for (double v : outside)
        t.f("/source/outside_m3", v);
    for (std::size_t c = 0; c < power.size(); ++c) {
        t.f("/cv/source_W", power[c]);
        t.xyz("/cv/moment_Wm", moment[c]);
        t.f("/cv/q_vol_W_m3", power[c] / pkg.cells.at(c).at("volume_m3").as<double>());
    }
    pkg.loads = Json{jsoncons::json_object_arg,
                     {{"sources", records},
                      {"package_input_W", input_sum},
                      {"package_integrated_W", integrated},
                      {"package_moment_Wm", geom},
                      {"package_geometry_moment_Wm", geom},
                      {"package_load_moment_Wm", load}}};
}
void balances(Package& pkg,
              const Json& input,
              const std::vector<long double>& out,
              const std::array<long double, 6>& sides,
              long double residual,
              long double norm) {
    auto& t = pkg.data;
    long double max_abs = -1, external = 0;
    I arg = 0;
    for (std::size_t c = 0; c < out.size(); ++c) {
        auto v = out[c] - t.at("/cv/source_W").real(c);
        t.f("/cv/balance_W", v);
        t.exact("/cv/balance_W", v);
        if (std::abs(v) > max_abs) {
            max_abs = std::abs(v);
            arg = c;
        }
    }
    const char* names[] = {"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"};
    Json side;
    for (int d = 0; d < 6; ++d) {
        side[names[d]] = static_cast<double>(sides[d]);
        t.f("/balance/side_W", sides[d]);
        t.exact("/balance/side_W", sides[d]);
        external += sides[d];
    }
    double watts = pkg.loads.at("package_input_W").as<double>();
    require(norm > 0 || (residual == 0 &&
                         t.at("/eq/x_K").bytes.find_first_not_of('\0') == std::string::npos),
            "nonzero solution for zero rhs");
    pkg.checks = Json{jsoncons::json_object_arg,
                      {{"input_W", watts},
                       {"external_W", double(external)},
                       {"global_W", double(external - watts)},
                       {"max_cell_abs_W", double(max_abs)},
                       {"argmax_cv", arg},
                       {"side_W", side},
                       {"residual_relative", norm > 0 ? double(std::sqrt(residual / norm)) : 0.}}};
    t.i("/balance/argmax_cv", arg);
    for (auto name : {"input_W", "external_W", "global_W", "max_cell_abs_W"})
        t.f(std::string("/balance/") + name, pkg.checks.at(name).as<double>());
    t.exact("/balance/external_W", external);
    t.exact("/balance/global_W", external - watts);
    t.exact("/balance/max_cell_abs_W", max_abs);
    require(input.at("boundary").at("sides") == "adiabatic", "side condition");
}
Package
structured(const Json& input, const Json& selection, const Tables& supplied, bool functional) {
    Package pkg;
    Grid g;
    g.build(input, selection, pkg);
    geometry(pkg, g, supplied);
    for (auto& cell : pkg.cells.array_range())
        cell["ambient_C"] = input.at("boundary").at("ambient_C");
    sources(pkg, input, supplied, pkg.cells, true);
    auto& t = pkg.data;
    auto& bc = input.at("boundary");
    double reference = t.at("/eq/reference_K").real(0);
    double bottom = bc.at("bottom_C").as<double>() + 273.15 - reference,
           ambient = bc.at("ambient_C").as<double>() + 273.15 - reference,
           h = bc.at("top_W_m2K").as<double>();
    require(h > 0, "convection");
    auto x = [&](I c) { return t.at("/eq/x_K").real(c); };
    std::vector<long double> out(g.count);
    std::array<long double, 6> sides{};
    I f = 0;
    for (int d = 0; d < 3; ++d) {
        auto ext = g.n;
        ++ext[d];
        for (I j = 0; j < ext[1]; ++j)
            for (I i = 0; i < ext[0]; ++i)
                for (I k = 0; k < ext[2]; ++k, ++f) {
                    Index p{i, j, k};
                    auto plane = p[d];
                    bool first = plane == 0, last = plane == g.n[d];
                    if (!first)
                        --p[d];
                    auto lo = g.id(p);
                    I hi = -1;
                    int side = first ? 2 * d + 1 : last ? 2 * d + 2 : 0;
                    auto mid = g.center(p), w = g.widths(p);
                    mid[d] = g.axes[d][plane];
                    V normal{};
                    normal[d] = first ? -1 : 1;
                    double area = w[(d + 1) % 3] * w[(d + 2) % 3], a = g.half_g(lo, d, area),
                           xf = x(lo);
                    if (!side) {
                        ++p[d];
                        hi = g.id(p);
                        double b = g.half_g(hi, d, area);
                        xf = (a * x(lo) + b * x(hi)) / (a + b);
                        double flux = b * (x(hi) - xf);
                        t.i("/face/internal", f);
                        t.f("/face/out_hi_W", flux);
                        out[hi] += flux;
                    } else if (side == 5)
                        xf = bottom;
                    else if (side == 6)
                        xf = (a * x(lo) + h * area * ambient) / (a + h * area);
                    double flux = a * (x(lo) - xf);
                    out[lo] += flux;
                    if (side)
                        sides[side - 1] += flux;
                    t.i("/face/lo", lo);
                    t.i("/face/hi", hi);
                    t.u("/face/side", side);
                    t.xyz("/face/normal", normal);
                    t.xyz("/face/centroid_m", mid);
                    t.f("/face/area_m2", area);
                    t.f("/face/T_face_K", xf + reference);
                    t.f("/face/out_lo_W", flux);
                }
    }
    if (!t.contains("/face/internal")) {
        t["/face/internal"] = {"i8", {0}, {}};
        t["/face/out_hi_W"] = {"f8", {0}, {}};
    }
    long double residual = 0, norm = 0;
    for (I c = 0; c < g.count; ++c) {
        auto p = g.index(c);
        auto w = g.widths(p);
        double rhs = t.at("/cv/source_W").real(c);
        long double ax = 0;
        for (int d = 0; d < 3; ++d) {
            double area = w[(d + 1) % 3] * w[(d + 2) % 3], a = g.half_g(c, d, area);
            std::string path = std::string("/struct/g") + "xyz"[d] + "_W_K";
            for (int sign : {-1, 1}) {
                auto q = p;
                q[d] += sign;
                double conductance = 0;
                if (q[d] >= 0 && q[d] < g.n[d]) {
                    I other = g.id(q);
                    conductance = sign < 0 ? t.at(path).real(other)
                                           : 1 / (1 / a + 1 / g.half_g(other, d, area));
                    ax += static_cast<long double>(conductance) * (x(c) - x(other));
                } else {
                    int side = 2 * d + (sign < 0 ? 1 : 2);
                    double diag = side == 5 ? a : side == 6 ? 1 / (1 / a + 1 / (h * area)) : 0;
                    double value = diag * (side == 5 ? bottom : ambient);
                    t.i("/struct/boundary_cv", c);
                    t.u("/struct/boundary_side", side);
                    t.f("/struct/boundary_diag_W_K", diag);
                    t.f("/struct/boundary_rhs_W", value);
                    rhs += value;
                    ax += static_cast<long double>(diag) * x(c);
                }
                if (sign > 0)
                    t.f(path, conductance);
            }
        }
        t.f("/eq/rhs_W", rhs);
        residual += (rhs - ax) * (rhs - ax);
        norm += static_cast<long double>(rhs) * rhs;
    }
    balances(pkg, input, out, sides, residual, norm);
    pkg.order =
        Json{jsoncons::json_object_arg,
             {{"cell", "j,i,k"},
              {"directions", Json{jsoncons::json_array_arg, {"-x", "+x", "-y", "+y", "-z", "+z"}}},
              {"rows", "ascending"},
              {"precision", "binary64"},
              {"accumulation", "long double"},
              {"boundary", "cv,side"},
              {"rounding", "nearest"}}};
    pkg.mg = Json{jsoncons::json_object_arg,
                  {{"settings", selection.at("settings")},
                   {"arrays", Json(jsoncons::json_array_arg)},
                   {"levels", Json(jsoncons::json_array_arg)}}};
    if (!functional) {
        auto mg = parse_json(supplied.at("/struct/mg").bytes);
        require(same_value(mg.at("settings"), selection.at("settings")) && !mg.at("levels").empty(),
                "missing MG settings or levels");
        for (auto& a : mg.at("arrays").array_range()) {
            auto path = a.at("path").as<std::string>();
            require(path.starts_with("/struct/mg_arrays/") &&
                        same_value(a, supplied.at(path).descriptor(path)) && !t.contains(path),
                    "MG reference");
            t[path] = supplied.at(path);
        }
        pkg.mg = mg;
    }
    t.json("/struct/order", pkg.order);
    t.json("/struct/mg", pkg.mg);
    return pkg;
}
} // namespace chipcae::io::screen_receipt
