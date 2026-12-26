#include "package.hpp"
namespace chipcae::io::screen_receipt {
namespace {
using Box = std::array<std::array<double, 2>, 3>;
bool contains(const Box& box, V p) {
    for (int d = 0; d < 3; ++d)
        if (p[d] < box[d][0] || p[d] > box[d][1])
            return false;
    return true;
}
Json locate(const Json& input, const Box& box, I region) {
    double bottom = 0;
    for (auto& layer : input.at("layers").array_range()) {
        double top = bottom + layer.at("thickness_um").as<double>() / 1e6;
        if (box[2][0] >= bottom && box[2][1] <= top) {
            Json die = nullptr, material = layer.at("material_id"), side = layer.at("layer_id");
            bool replaced = false;
            auto replace = [&](const Json& item, bool chip) {
                if (item.at("layer_id") != layer.at("layer_id"))
                    return;
                auto r = item.at("rect_um").as<std::array<double, 4>>();
                for (int d = 0; d < 2; ++d)
                    if (box[d][1] <= r[d] / 1e6 || box[d][0] >= r[d + 2] / 1e6)
                        return;
                for (int d = 0; d < 2; ++d)
                    require(box[d][0] >= r[d] / 1e6 && box[d][1] <= r[d + 2] / 1e6,
                            "mixed support");
                require(!replaced, "overlapping regions");
                replaced = true;
                material = item.at("material_id");
                if (chip) {
                    die = item.at("die_id");
                    side = die;
                } else
                    side = "block/" + std::to_string(item.at("block_id").as<I>());
            };
            const auto blocks =
                input.get_value_or<Json>("material_blocks", Json(jsoncons::json_array_arg));
            for (const auto& block : blocks.array_range())
                replace(block, false);
            for (auto& chip : input.at("dies").array_range())
                replace(chip, true);
            return Json{jsoncons::json_object_arg,
                        {{"native_region_id", region},
                         {"material_id", material},
                         {"material_side", side},
                         {"die_id", die},
                         {"layer_id", layer.at("layer_id")}}};
        }
        bottom = top;
    }
    require(false, "unresolved layer");
    return {};
}
} // namespace
Package hmm(const Json& input, const Json& selection, const Tables& s) {
    Package pkg;
    auto& t = pkg.data;
    std::string vtk = "/VTKHDF/", data = vtk + "CellData/";
    auto count = [&](const std::string& path) { return s.at(path).size(); };
    auto copy = [&](const std::string& path, const std::string& type, Dims dims) -> const Array& {
        return t.emplace(path, s.get(path, type, dims)).first->second;
    };
    auto i = [&](const std::string& path, std::size_t j) { return t.at(path).integer(j); };
    auto f = [&](const std::string& path, std::size_t j) { return t.at(path).real(j); };
    auto index = [&](const std::string& path, std::size_t j, std::size_t bound) {
        I v = i(path, j);
        require(v >= 0 && static_cast<std::size_t>(v) < bound, path + " index");
        return static_cast<std::size_t>(v);
    };
    auto offsets = [&](const std::string& path, std::size_t rows, std::size_t end) {
        copy(path, "i8", {rows + 1});
        require(i(path, 0) == 0 && index(path, rows, end + 1) == end, path + " endpoints");
        for (std::size_t j = 0; j < rows; ++j)
            require(i(path, j) < i(path, j + 1), path + " empty or reversed row");
    };
    auto C = count("/cv/native_region_id"), E = count(data + "cv_id"),
         P = count(vtk + "Points") / 3, F = count("/face/lo"), D = count("/eq/x_K"),
         N = count("/eq/col"), inc = count("/cv/face"), internal = count("/face/internal");
    require(C > 0 && C <= 53000 && E >= C && F > 0 && P > 0 && D > 0 && D <= F &&
                inc == F + internal,
            "HMM counts");
    pkg.dofs = D;
    pkg.order = "native CSR and local face order";
    for (auto path : {"NumberOfPoints", "NumberOfCells", "NumberOfConnectivityIds"})
        copy(vtk + path, "i8", {1});
    require(index(vtk + "NumberOfPoints", 0, P + 1) == P &&
                index(vtk + "NumberOfCells", 0, E + 1) == E &&
                index(vtk + "NumberOfConnectivityIds", 0, 8 * E + 1) == 8 * E,
            "VTK counts");
    copy(vtk + "Points", "f8", {P, 3});
    copy(vtk + "Connectivity", "i8", {8 * E});
    copy(vtk + "Offsets", "i8", {E + 1});
    copy(vtk + "Types", "u1", {E});
    for (auto name : {"elem_gid", "subcell", "cv_id", "native_region_id"})
        copy(data + name, "i8", {E});
    for (auto name : {"volume_m3", "T_cell_K"})
        copy(data + name, "f8", {E});
    copy("/cv/native_region_id", "i8", {C});
    copy("/cv/part", "i8", {E});
    offsets("/cv/part_off", C, E);
    Json parts = Json(jsoncons::json_array_arg);
    // The mixed finite difference of a box indicator has just eight corners.
    // Zero difference against the domain proves unit coverage, including at
    // nonconforming interfaces, without rasterising or summing rounded volumes.
    std::map<V, I> coverage;
    auto cover = [&](const Box& box, I weight) {
        for (unsigned mask = 0; mask < 8; ++mask) {
            V point{};
            for (int d = 0; d < 3; ++d)
                point[d] = box[d][(mask >> d) & 1];
            auto& count = coverage[point];
            count += std::popcount(mask) % 2 ? -weight : weight;
            if (!count)
                coverage.erase(point);
        }
    };
    double height = 0;
    for (auto& layer : input.at("layers").array_range())
        height += layer.at("thickness_um").as<double>();
    Box domain{};
    for (int d = 0; d < 3; ++d) {
        auto extent = (d == 2 ? height : input.at("footprint_um").at(d).as<double>()) / 1e6;
        domain[d] = {0, extent};
        const auto& axis = selection.at("axes_m").at(std::string(1, "xyz"[d]));
        require(axis.is_array() && axis.size() > 1 && axis.at(0) == 0 &&
                    axis.at(axis.size() - 1) == extent,
                "plan footprint");
        for (std::size_t a = 1; a < axis.size(); ++a)
            require(axis.at(a).is_number() && axis.at(a) > axis.at(a - 1), "nonincreasing axis");
    }
    cover(domain, -1);
    std::map<I, Json> regions;
    require(i(vtk + "Offsets", E) == static_cast<I>(8 * E), "last offset");
    std::pair<I, I> previous{-1, -1};
    for (std::size_t e = 0; e < E; ++e) {
        auto key = std::pair{i(data + "elem_gid", e), i(data + "subcell", e)};
        require(key > previous && key.first >= 0 && key.second >= 0 && i(vtk + "Types", e) == 12 &&
                    i(vtk + "Offsets", e) == static_cast<I>(8 * e),
                "element order or type");
        previous = key;
        std::array<V, 8> corners;
        for (int a = 0; a < 8; ++a) {
            auto p = index(vtk + "Connectivity", 8 * e + a, P);
            for (int d = 0; d < 3; ++d)
                corners[a][d] = f(vtk + "Points", 3 * p + d);
        }
        Box box;
        V center;
        double volume = 1;
        for (int d = 0; d < 3; ++d) {
            box[d] = {corners[0][d], corners[6][d]};
            require(box[d][1] > box[d][0], "nonpositive hex");
            volume *= box[d][1] - box[d][0];
            center[d] = (box[d][1] + box[d][0]) / 2;
        }
        for (int a = 0; a < 8; ++a)
            require(corners[a] ==
                        V{box[0][a % 4 == 1 || a % 4 == 2], box[1][a % 4 >= 2], box[2][a >= 4]},
                    "VTK hex order");
        auto c = index(data + "cv_id", e, C);
        auto region = i(data + "native_region_id", e);
        require(region == i("/cv/native_region_id", c) && volume > 0 &&
                    volume == f(data + "volume_m3", e),
                "piece assignment");
        require(region >= 0, "negative region");
        cover(box, 1);
        auto r = locate(input, box, region);
        auto [pos, added] = regions.emplace(region, r);
        require(added || pos->second == r, "mixed native region");
        parts.push_back(Json{jsoncons::json_object_arg,
                             {{"cv_id", c},
                              {"die_id", r.at("die_id")},
                              {"native_region_id", region},
                              {"bounds_m", box},
                              {"xyz_m", center},
                              {"volume_m3", volume},
                              {"T_cell_K", f(data + "T_cell_K", e)},
                              {"ambient_C", input.at("boundary").at("ambient_C")}}});
    }
    require(coverage.empty(), "overlapping or missing HMM support");
    std::set<Json> sides_used;
    for (auto& [id, r] : regions) {
        require(sides_used.insert(r.at("material_side")).second, "duplicate material side");
        pkg.regions.push_back(r);
    }
    for (std::size_t c = 0; c < C; ++c) {
        double vol = 0, temp = 0;
        V center{};
        I last = -1;
        Json supports = Json(jsoncons::json_array_arg), boxes = Json(jsoncons::json_array_arg);
        for (I j = i("/cv/part_off", c); j < i("/cv/part_off", c + 1); ++j) {
            auto e = index("/cv/part", j, E);
            require(static_cast<I>(e) > last && index(data + "cv_id", e, C) == c, "part inverse");
            double v = f(data + "volume_m3", e);
            vol += v;
            if (last < 0)
                temp = f(data + "T_cell_K", e);
            require(temp > 0 && temp == f(data + "T_cell_K", e), "piece temperature");
            last = e;
            supports.push_back(e);
            boxes.push_back(parts.at(e).at("bounds_m"));
            for (int d = 0; d < 3; ++d)
                center[d] += v * parts.at(e).at("xyz_m").at(d).as<double>();
        }
        for (auto& v : center)
            v /= vol;
        t.f("/cv/volume_m3", vol);
        t.f("/cv/T_cell_K", temp);
        t.xyz("/cv/centroid_m", center);
        Json cell = parts.at(supports.at(0).as<std::size_t>());
        bool inside = false;
        for (auto& b : boxes.array_range())
            inside |= contains(b.as<Box>(), center);
        if (inside)
            cell["xyz_m"] = center;
        cell["parts"] = supports;
        cell["volume_m3"] = vol;
        cell["boxes"] = boxes;
        pkg.cells.push_back(cell);
    }
    sources(pkg, input, s, parts, false);
    offsets("/cv/face_off", C, inc);
    copy("/cv/face", "i8", {inc});
    offsets("/eq/row_off", D, N);
    copy("/eq/col", "i8", {N});
    copy("/eq/A_W_K", "f8", {N});
    copy("/eq/face", "i8", {D});
    copy("/eq/dof", "i8", {F});
    copy("/eq/x_K", "f8", {D});
    copy("/eq/rhs_W", "f8", {D});
    double reference = copy("/eq/reference_K", "f8", {1}).real(0);
    for (auto path : {"lo", "hi"})
        copy(std::string("/face/") + path, "i8", {F});
    copy("/face/side", "u1", {F});
    copy("/face/area_m2", "f8", {F});
    copy("/face/centroid_m", "f8", {F, 3});
    copy("/face/normal", "f8", {F, 3});
    auto& bc = input.at("boundary");
    double bottom = bc.at("bottom_C").as<double>() + 273.15 - reference,
           ambient = bc.at("ambient_C").as<double>() + 273.15 - reference;
    std::vector<std::map<I, double>> rows(D);
    std::vector<double> rhs(D), lo(F), hi(F);
    std::vector<unsigned> visited(F);
    // Reconstruct boundary patches and common rectangles from the two
    // independent piece lists. This also checks the lo-to-hi orientation.
    std::set<std::tuple<std::size_t, I, V>> patches;
    auto face_geometry = [&](std::size_t face, std::size_t left, std::size_t side, double area) {
        V center{}, normal{};
        int axis = -1;
        for (int d = 0; d < 3; ++d) {
            center[d] = f("/face/centroid_m", 3 * face + d);
            normal[d] = f("/face/normal", 3 * face + d);
            if (normal[d] != 0) {
                require(axis < 0 && std::abs(normal[d]) == 1, "invalid face normal");
                axis = d;
            }
        }
        require(axis >= 0 && patches.emplace(left, i("/face/hi", face), center).second,
                "zero normal or duplicate patch");
        int positive = normal[axis] > 0;
        auto matches = [&](const Box& box, const Box& other) {
            double product = 1;
            for (int d = 0; d < 3; ++d) {
                if (d == axis)
                    continue;
                auto a = std::max(box[d][0], other[d][0]), b = std::min(box[d][1], other[d][1]);
                if (!(a < b) || (a + b) / 2 != center[d])
                    return false;
                product *= b - a;
            }
            return product == area;
        };
        for (auto& l : pkg.cells.at(left).at("boxes").array_range()) {
            auto box = l.as<Box>();
            if (box[axis][positive] != center[axis])
                continue;
            if (side) {
                if (center[axis] == domain[axis][positive] && matches(box, box))
                    return true;
            } else {
                auto right = index("/face/hi", face, C);
                for (auto& r : pkg.cells.at(right).at("boxes").array_range()) {
                    auto other = r.as<Box>();
                    if (other[axis][1 - positive] == center[axis] && matches(box, other))
                        return true;
                }
            }
        }
        return false;
    };
    for (std::size_t a = 0; a < F; ++a) {
        auto side = index("/face/side", a, 7);
        auto dof = i("/eq/dof", a);
        auto left = index("/face/lo", a, C);
        if (side)
            require(i("/face/hi", a) == -1, "boundary neighbor");
        else {
            require(index("/face/hi", a, C) != left, "self face");
            t.i("/face/internal", a);
        }
        auto area = f("/face/area_m2", a);
        require(area > 0 && face_geometry(a, left, side, area),
                "face support, area or orientation");
        if (side)
            for (std::size_t d = 0; d < 3; ++d)
                require(f("/face/normal", 3 * a + d) ==
                            ((side - 1) / 2 == d ? (side % 2 ? -1 : 1) : 0),
                        "boundary orientation");
        double lambda = bottom, diag = side == 6 ? area * bc.at("top_W_m2K").as<double>() : 0;
        if (side == 5)
            require(dof == -1, "fixed bottom");
        else {
            auto row = index("/eq/dof", a, D);
            require(index("/eq/face", row, F) == a, "dof inverse");
            lambda = f("/eq/x_K", row);
            rows[row][dof] = diag;
            rhs[row] = diag * ambient;
        }
        t.f("/eq/lambda_K", lambda);
        t.f("/face/T_face_K", lambda + reference);
        t.f("/eq/boundary_diag_W_K", diag);
        t.f("/eq/boundary_rhs_W", diag * ambient);
    }
    copy("/local/alpha_W_K", "f8", {C});
    copy("/local/b_W_K", "f8", {inc});
    auto M = count("/local/S_W_K");
    copy("/local/S_W_K", "f8", {M});
    offsets("/local/block_off", C, M);
    copy("/local/L", "f8", {inc, 4});
    copy("/local/restore", "f8", {C, 4});
    std::vector<long double> outward(C);
    for (std::size_t c = 0; c < C; ++c) {
        I first = i("/cv/face_off", c), n = i("/cv/face_off", c + 1) - first,
          block = i("/local/block_off", c);
        require(i("/local/block_off", c + 1) - block == n * n, "local block shape");
        auto dot = [&](const std::string& path, std::size_t row) {
            double v = f(path, 4 * row) * f("/cv/source_W", c);
            for (int d = 0; d < 3; ++d)
                v += f(path, 4 * row + 1 + d) * f("/cv/moment_Wm", 3 * c + d);
            return v;
        };
        double base = f("/eq/lambda_K", index("/cv/face", first, F)),
               restore = dot("/local/restore", c), alpha = f("/local/alpha_W_K", c);
        require(alpha > 0, "nonpositive alpha");
        for (I r = 0; r < n; ++r) {
            auto face = index("/cv/face", first + r, F);
            I row = i("/eq/dof", face);
            double load = dot("/local/L", first + r), value = f("/eq/lambda_K", face), flux = load;
            t.f("/local/load_W", load);
            restore += f("/local/b_W_K", first + r) * (value - base);
            if (row >= 0)
                rhs[row] += load;
            for (I j = 0; j < n; ++j) {
                auto other = index("/cv/face", first + j, F);
                I col = i("/eq/dof", other);
                double coeff = f("/local/S_W_K", block + r * n + j),
                       lambda = f("/eq/lambda_K", other);
                if (r != j)
                    flux -= coeff * (lambda - value);
                if (row >= 0) {
                    if (col < 0)
                        rhs[row] -= coeff * lambda;
                    else
                        rows[row][col] += coeff;
                }
            }
            bool left = i("/face/lo", face) == static_cast<I>(c);
            require(left || i("/face/hi", face) == static_cast<I>(c), "incidence");
            auto bit = left ? 1u : 2u;
            require(!(visited[face] & bit), "duplicate incidence");
            visited[face] |= bit;
            (left ? lo : hi)[face] = flux;
            outward[c] += flux;
        }
        require(reference + base + restore / alpha == f("/cv/T_cell_K", c), "cell recovery");
    }
    std::array<long double, 6> sides{};
    for (std::size_t a = 0; a < F; ++a) {
        I side = i("/face/side", a);
        require(visited[a] == (side ? 1u : 3u), "missing incidence");
        t.f("/face/out_lo_W", lo[a]);
        if (side)
            sides[side - 1] += lo[a];
        else
            t.f("/face/out_hi_W", hi[a]);
    }
    if (!internal) {
        t["/face/internal"] = {"i8", {0}, {}};
        t["/face/out_hi_W"] = {"f8", {0}, {}};
    }
    long double residual = 0, norm = 0;
    for (std::size_t row = 0; row < D; ++row) {
        require(index("/eq/dof", index("/eq/face", row, F), D) == row &&
                    rhs[row] == f("/eq/rhs_W", row),
                "assembled RHS");
        // Match the Dot2 update and final binary64 rounding of residual_dd.
        double high = rhs[row], low = 0;
        std::set<I> cols;
        for (I a = i("/eq/row_off", row); a < i("/eq/row_off", row + 1); ++a) {
            auto col = index("/eq/col", a, D);
            double value = f("/eq/A_W_K", a);
            require(cols.insert(col).second && rows[row][col] == value, "assembled CSR");
            rows[row].erase(col);
            double x = f("/eq/x_K", col);
            double term = -value * x;
            double sum = high + term, part = sum - high;
            low += ((high - (sum - part)) + (term - part)) + std::fma(-value, x, -term);
            high = sum;
        }
        for (auto& [col, v] : rows[row])
            require(v == 0, "missing CSR entry");
        const long double delta = high + low;
        residual += delta * delta;
        norm += static_cast<long double>(rhs[row]) * rhs[row];
    }
    balances(pkg, input, outward, sides, residual, norm);
    return pkg;
}
} // namespace chipcae::io::screen_receipt
