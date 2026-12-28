#include <algorithm>
#include <chipcae/mesh/screen_layer_check/check.hpp>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
namespace chipcae::mesh::screen_layer_check {
using J = ObjectV1;
namespace {
ResultV1 bad(const std::string& key) {
    J a;
    a["error_object"] = key;
    return {a, true, "invalid object: " + key};
}
double number(const J& d, const std::string& key) {
    if (!d.contains(key) || !d.at(key).is_number())
        throw std::runtime_error(key);
    double v = d.at(key).as<double>();
    if (!std::isfinite(v))
        throw std::runtime_error(key);
    return v;
}
std::size_t shape(const J& d) {
    const auto& s = d.at("shape");
    if (!s.is_array() || s.size() != 3)
        throw std::runtime_error("shape");
    std::size_t n = 1;
    for (const auto& x : s.array_range()) {
        if (!x.is_uint64() || x.as<uint64_t>() == 0 ||
            x.as<uint64_t>() > std::numeric_limits<std::size_t>::max() / n)
            throw std::runtime_error("shape");
        n *= x.as<std::size_t>();
    }
    return n;
}
J array() {
    return J::array();
}
} // namespace
ResultV1 validate(const J& d) {
    if (d.empty())
        return bad("layers");
    if (d.contains("raw_json")) {
        if (d.size() != 1)
            return bad("raw_json");
        try {
            return validate(parse_request(d.at("raw_json").as<std::string>()));
        } catch (const std::exception& e) {
            return bad(e.what());
        }
    }
    if (d.contains("tensor_kind"))
        return bad("tensor_kind");
    if (d.contains("read_method") && d.at("read_method").as<std::string>() != "analytic/1")
        return bad("read_method");
    if (d.contains("shape")) {
        try {
            const auto n = shape(d);
            if (d.contains("cv_dof")) {
                std::set<std::size_t> seen;
                for (const auto& x : d.at("cv_dof").array_range()) {
                    auto v = x.as<std::size_t>();
                    if (v >= n || !seen.insert(v).second)
                        return bad("cv_dof");
                }
                if (seen.size() != n)
                    return bad("cv_dof");
                // A pure shape/cv_dof contract succeeds alone; any other field
                // (layer or not) means a mixed request, so keep validating it
                // as a layer request instead of returning early.
                bool shape_contract_only = true;
                for (const auto& member : d.object_range())
                    shape_contract_only = shape_contract_only &&
                                          (member.key() == "shape" || member.key() == "cv_dof" ||
                                           member.key() == "read_method");
                if (shape_contract_only)
                    return {J(), false, {}};
            }
        } catch (...) {
            return bad("shape");
        }
    }
    if (d.contains("block_source_id")) {
        for (const auto& x : d.at("block_source_id").array_range()) {
            bool found = false;
            for (const auto& y : d.at("input_block_id").array_range())
                if (x == y)
                    found = true;
            if (!found)
                return bad("block_source_id");
        }
    }
    for (const auto* key : {"z", "material", "cell_id", "temperatures"})
        if (!d.contains(key) || !d.at(key).is_array() || d.at(key).empty())
            return bad(key);
    if (!d.contains("reference_K"))
        return bad("reference_K");
    try {
        (void)number(d, "reference_K");
        if (number(d, "area") <= 0)
            return bad("area");
        const auto& z = d.at("z");
        const auto n = z.size() - 1;
        if (n == 0)
            return bad("z");
        for (std::size_t i = 0; i < z.size(); ++i)
            if (!z[i].is_number() || !std::isfinite(z[i].as<double>()) ||
                (i && z[i].as<double>() <= z[i - 1].as<double>()))
                return bad("z");
        for (const auto* key : {"material", "cell_id", "k"})
            if (!d.contains(key) || d.at(key).size() != n)
                return bad(key);
        if (d.at("temperatures").size() != n + 1)
            return bad("temperatures");
        std::set<std::string> ids;
        for (const auto& id : d.at("cell_id").array_range())
            if (!ids.insert(id.to_string()).second)
                return bad("cell_id");
        for (const auto& k : d.at("k").array_range())
            if (!k.is_number() || !std::isfinite(k.as<double>()) || k.as<double>() <= 0)
                return bad("k");
        for (const auto& t : d.at("temperatures").array_range())
            if (!t.is_number() || !std::isfinite(t.as<double>()))
                return bad("temperatures");
    } catch (const std::exception& e) {
        return bad(e.what());
    }
    J a;
    a["cell_id"] = d.at("cell_id");
    a["geometry_retained"] = true;
    return {a, false, {}};
}
ResultV1 check_interfaces(const J& d) try {
    for (const auto* key : {"reference_K", "left_K", "right_K", "k_left", "k_right"}) {
        const double value = number(d, key);
        if ((std::string(key) == "k_left" || std::string(key) == "k_right") && value <= 0)
            return bad(key);
    }
    if (!d.at("z").is_array() || d.at("z").size() < 3)
        return bad("z");
    for (std::size_t i = 0; i < d.at("z").size(); ++i) {
        double z = d.at("z")[i].as<double>();
        if (!std::isfinite(z) || (i && z <= d.at("z")[i - 1].as<double>()))
            return bad("z");
    }
    for (const auto* key : {"left_layer", "right_layer"}) {
        const double value = number(d, key);
        if (value < 0 || std::trunc(value) != value ||
            value >= static_cast<double>(std::numeric_limits<std::size_t>::max()))
            return bad("right_layer");
    }
    const auto l = d.at("left_layer").as<std::size_t>(), r = d.at("right_layer").as<std::size_t>();
    if (l >= d.at("z").size() - 1 || r >= d.at("z").size() - 1 || r != l + 1)
        return bad("right_layer");
    const auto& p = d.at("parent");
    auto valid_face = [](const J& v) {
        if (!v.is_array() || v.size() != 4)
            return false;
        for (const auto& coordinate : v.array_range())
            if (!coordinate.is_number() || !std::isfinite(coordinate.as<double>()))
                return false;
        const double area =
            (v[1].as<double>() - v[0].as<double>()) * (v[3].as<double>() - v[2].as<double>());
        return v[0].as<double>() < v[1].as<double>() && v[2].as<double>() < v[3].as<double>() &&
               std::isfinite(area) && area > 0;
    };
    if (!valid_face(p))
        return bad("parent");
    for (const auto* side : {"left", "right"}) {
        std::vector<double> xs{p[0].as<double>(), p[1].as<double>()},
            ys{p[2].as<double>(), p[3].as<double>()};
        for (const auto& v : d.at(side).array_range()) {
            if (!valid_face(v) || v[0] < p[0] || v[1] > p[1] || v[2] < p[2] || v[3] > p[3])
                return bad(side);
            for (const auto& coordinate : v.array_range())
                if (!coordinate.is_number() || !std::isfinite(coordinate.as<double>()))
                    return bad(side);
            xs.push_back(v[0].as<double>());
            xs.push_back(v[1].as<double>());
            ys.push_back(v[2].as<double>());
            ys.push_back(v[3].as<double>());
        }
        std::sort(xs.begin(), xs.end());
        xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
        std::sort(ys.begin(), ys.end());
        ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
        for (std::size_t i = 1; i < xs.size(); ++i)
            for (std::size_t j = 1; j < ys.size(); ++j) {
                int count = 0;
                for (const auto& v : d.at(side).array_range())
                    if (v[0].as<double>() <= xs[i - 1] && v[1].as<double>() >= xs[i] &&
                        v[2].as<double>() <= ys[j - 1] && v[3].as<double>() >= ys[j])
                        ++count;
                if (count != 1)
                    return bad(side);
            }
    }
    for (const auto& association : std::array<std::pair<const char*, const char*>, 2>{
             {{"left", "cell_id"}, {"right", "right_cell_id"}}}) {
        if (d.at(association.first).size() != d.at(association.second).size())
            return bad(association.second);
        std::set<std::string> ids;
        for (const auto& id : d.at(association.second).array_range())
            if (!ids.insert(id.to_string()).second)
                return bad(association.second);
    }
    J a;
    for (const auto* k : {"area_m2", "coverage", "left_W", "right_W"})
        a[k] = array();
    double total = 0, balance = 0;
    for (const auto& x : d.at("left").array_range()) {
        double row_area = 0, row_left = 0, row_right = 0;
        for (const auto& y : d.at("right").array_range()) {
            const double dx = std::min(x[1].as<double>(), y[1].as<double>()) -
                              std::max(x[0].as<double>(), y[0].as<double>());
            const double dy = std::min(x[3].as<double>(), y[3].as<double>()) -
                              std::max(x[2].as<double>(), y[2].as<double>());
            if (dx <= 0 || dy <= 0)
                continue;
            const double ar = dx * dy;
            if (!std::isfinite(ar) || ar <= 0)
                return bad("overlap");
            double g1 = 2 * ar * number(d, "k_left") /
                        (d.at("z")[l + 1].as<double>() - d.at("z")[l].as<double>()),
                   g2 = 2 * ar * number(d, "k_right") /
                        (d.at("z")[r + 1].as<double>() - d.at("z")[r].as<double>());
            if (!std::isfinite(g1) || !std::isfinite(g2) || g1 <= 0 || g2 <= 0)
                return bad("conductance");
            // Compute the shared flux before rounding a face temperature. Scale the
            // harmonic conductance to avoid overflow in g1 + g2 or g1 * g2.
            const double small = std::min(g1, g2), large = std::max(g1, g2);
            const double g = small / (1 + small / large);
            const long double delta = static_cast<long double>(number(d, "left_K")) -
                                      static_cast<long double>(number(d, "right_K"));
            const double w1 = static_cast<double>(g * delta), w2 = -w1;
            if (!std::isfinite(g) || g <= 0 || !std::isfinite(w1) || !std::isfinite(w2))
                return bad("interface_flux");
            row_area += ar;
            row_left += w1;
            row_right += w2;
            total += ar;
            balance += w1 + w2;
        }
        if (!std::isfinite(row_area) || !std::isfinite(row_left) || !std::isfinite(row_right))
            return bad("interface_flux");
        a["area_m2"].push_back(row_area);
        a["coverage"].push_back(1);
        a["left_W"].push_back(row_left);
        a["right_W"].push_back(row_right);
    }
    if (!std::isfinite(total) || !std::isfinite(balance))
        return bad("balance");
    a["total_area_m2"] = total;
    a["global_balance_W"] = balance;
    return {a, false, {}};
} catch (const std::exception& e) {
    return bad(e.what());
}
ResultV1 execute(const J& request) {
    if (request.at("schema").as<std::string>() != "layer-check-test/1")
        return bad("schema");
    const auto op = request.at("operation").as<std::string>();
    const auto& d = request.at("data");
    J a;
    if (op == "validate")
        return validate(d);
    if (d.contains("raw_json"))
        return bad("raw_json");
    if (op == "interfaces")
        return check_interfaces(d);
    if (op == "compare" || op == "cost" || op == "engineering" || op == "roundtrip")
        return compare(request);
    if (op == "dispatch")
        return bad("lock");
    if (op == "gate") {
        double v = number(d, "value"), t = number(d, "threshold");
        const auto s = d.at("operator").as<std::string>();
        if (s != "<" && s != "<=")
            return bad("operator");
        a["status"] = (s == "<" ? v < t : v <= t) ? "PASS" : "FAIL";
    } else if (op == "series") {
        auto v = validate(d);
        if (v.rejected)
            return v;
        // Shape validation cannot substitute for the series layer contract.
        auto layers = d;
        layers.erase("shape");
        layers.erase("cv_dof");
        v = validate(layers);
        if (v.rejected)
            return v;
        double resistance = 0;
        std::vector<double> rs;
        for (std::size_t i = 0; i < d.at("k").size(); ++i) {
            const double denominator = d.at("k")[i].as<double>() * number(d, "area");
            const double r =
                (d.at("z")[i + 1].as<double>() - d.at("z")[i].as<double>()) / denominator;
            if (!std::isfinite(denominator) || denominator <= 0 || !std::isfinite(r) || r <= 0)
                return bad("resistance");
            rs.push_back(r);
            resistance += r;
        }
        if (!std::isfinite(resistance) || resistance <= 0)
            return bad("resistance");
        const auto& ts = d.at("temperatures");
        double flow = (ts[0].as<double>() - ts[ts.size() - 1].as<double>()) / resistance;
        const double interface = ts[0].as<double>() - flow * rs[0];
        if (!std::isfinite(flow) || !std::isfinite(interface))
            return bad("temperatures");
        a["resistance_K_W"] = resistance;
        a["interface_K"] = interface;
        a["flow_W"] = flow;
        a["layer_drop_K"] = array();
        a["outward_W"] = array();
        a["balance_W"] = array();
        std::vector<double> flows;
        double balance_sum = 0;
        for (std::size_t i = 0; i < rs.size(); ++i) {
            const double layer_flow = (ts[i].as<double>() - ts[i + 1].as<double>()) / rs[i];
            if (!std::isfinite(layer_flow))
                return bad("temperatures");
            flows.push_back(layer_flow);
        }
        for (std::size_t i = 0; i < rs.size(); ++i) {
            double t0 = ts[i].as<double>(), t1 = ts[i + 1].as<double>();
            double lo = -flows[i], hi = flows[i];
            a["layer_drop_K"].push_back(t0 - t1);
            J pair = array();
            pair.push_back(lo);
            pair.push_back(hi);
            a["outward_W"].push_back(pair);
            // Heat left at layer i's upper face: what enters from layer i minus what
            // leaves into layer i+1. The top face is the stack boundary, where the
            // flux leaves through outward_W, so nothing is left there.
            const double balance = i + 1 < flows.size() ? flows[i] - flows[i + 1] : 0.;
            if (!std::isfinite(t0 - t1) || !std::isfinite(balance))
                return bad("temperatures");
            a["balance_W"].push_back(balance);
            balance_sum += balance;
        }
        // The global balance is the sum of the per-layer balances (q_0 - q_last), so
        // boundary outward flux plus heat left inside is zero.
        if (!std::isfinite(balance_sum))
            return bad("temperatures");
        a["global_balance_W"] = balance_sum;
    } else if (op == "affine" || op == "sweep") {
        for (const auto* key : {"gradient", "tensor_diag"}) {
            if (!d.at(key).is_array() || d.at(key).size() != 3)
                return bad(key);
            for (const auto& value : d.at(key).array_range()) {
                if (!value.is_number() || !std::isfinite(value.as<double>()) ||
                    (std::string(key) == "tensor_diag" && value.as<double>() <= 0))
                    return bad(key);
            }
        }
        a["q_W_m2"] = array();
        J out = array();
        double balance = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            double q = -d.at("gradient")[i].as<double>() * d.at("tensor_diag")[i].as<double>();
            if (!std::isfinite(q))
                return bad("gradient");
            a["q_W_m2"].push_back(q);
            double area = 1;
            if (op == "affine")
                for (std::size_t b = 0; b < 3; ++b) {
                    const auto& bounds = d.at("bounds");
                    double width = bounds[2 * b + 1].as<double>() - bounds[2 * b].as<double>();
                    if (!std::isfinite(width) || width <= 0)
                        return bad("bounds");
                    if (b != i)
                        area *= width;
                }
            if (!std::isfinite(area) || !std::isfinite(q * area))
                return bad("bounds");
            out.push_back(-q * area);
            out.push_back(q * area);
            balance += -q + q;
        }
        if (op == "affine") {
            a["outward_W"] = out;
            a["global_balance_W"] = balance;
        } else {
            const auto count = shape(d);
            double r = 0;
            const double thickness = number(d, "thickness_m"), area = number(d, "area_m2");
            if (thickness <= 0)
                return bad("thickness_m");
            if (area <= 0)
                return bad("area_m2");
            if (!d.at("k").is_array() || d.at("k").empty())
                return bad("k");
            for (const auto& k : d.at("k").array_range()) {
                if (!k.is_number() || !std::isfinite(k.as<double>()) || k.as<double>() <= 0)
                    return bad("k");
                double denominator = k.as<double>() * area;
                double layer = thickness / denominator;
                if (!std::isfinite(denominator) || denominator <= 0 || !std::isfinite(layer) ||
                    layer <= 0)
                    return bad("k");
                r += layer;
            }
            if (!std::isfinite(r) || !std::isfinite(number(d, "delta_K") / r))
                return bad("resistance");
            a["resistance_K_W"] = r;
            a["flow_W"] = number(d, "delta_K") / r;
            // Sample the manufactured affine field on the requested nodal grid.
            std::array<std::size_t, 3> dims{};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                dims[axis] = d.at("shape")[axis].as<std::size_t>();
                if (dims[axis] < 2)
                    return bad("shape");
            }
            std::vector<double> field(count);
            auto index = [&](std::size_t i, std::size_t j, std::size_t k) {
                return (i * dims[1] + j) * dims[2] + k;
            };
            double peak = -std::numeric_limits<double>::infinity(), error = 0;
            a["peak_xyz"] = array();
            for (std::size_t i = 0; i < dims[0]; ++i)
                for (std::size_t j = 0; j < dims[1]; ++j)
                    for (std::size_t k = 0; k < dims[2]; ++k) {
                        const std::array<std::size_t, 3> ijk{i, j, k};
                        J xyz = array();
                        double t = 300;
                        for (std::size_t axis = 0; axis < 3; ++axis) {
                            double x = static_cast<double>(ijk[axis]) /
                                       static_cast<double>(dims[axis] - 1);
                            xyz.push_back(x);
                            t += x * d.at("gradient")[axis].as<double>();
                        }
                        if (!std::isfinite(t))
                            return bad("gradient");
                        field[index(i, j, k)] = t;
                        if (t > peak) {
                            peak = t;
                            a["peak_xyz"] = array();
                        }
                        if (t == peak)
                            a["peak_xyz"].push_back(xyz);
                    }
            // Recover each cell's centre from its eight nodal values and compare
            // with the independent analytic value at that centre.
            for (std::size_t i = 1; i < dims[0]; ++i)
                for (std::size_t j = 1; j < dims[1]; ++j)
                    for (std::size_t k = 1; k < dims[2]; ++k) {
                        double recovered = 0, analytic = 300;
                        for (std::size_t x = i - 1; x <= i; ++x)
                            for (std::size_t y = j - 1; y <= j; ++y)
                                for (std::size_t z = k - 1; z <= k; ++z)
                                    recovered += field[index(x, y, z)] / 8;
                        const std::array<std::size_t, 3> ijk{i, j, k};
                        for (std::size_t axis = 0; axis < 3; ++axis)
                            analytic += (static_cast<double>(ijk[axis]) - .5) /
                                        static_cast<double>(dims[axis] - 1) *
                                        d.at("gradient")[axis].as<double>();
                        double residual = std::abs(recovered - analytic);
                        if (residual <=
                            16 * std::numeric_limits<double>::epsilon() * std::abs(analytic))
                            residual = 0;
                        error = std::max(error, residual);
                    }
            a["peak_K"] = peak;
            a["delta_K"] = error;
        }
    } else if (op == "structured") {
        auto n = shape(d);
        if (d.at("cells").size() != n)
            return bad("cells");
        std::vector<J> cells(n);
        std::set<std::size_t> cvs, dofs;
        auto nx = d.at("shape")[0].as<std::size_t>(), nz = d.at("shape")[2].as<std::size_t>();
        for (const auto& c : d.at("cells").array_range()) {
            const auto& ijk = c.at("ijk");
            auto i = ijk[0].as<std::size_t>(), j = ijk[1].as<std::size_t>(),
                 k = ijk[2].as<std::size_t>();
            if (i >= nx || j >= d.at("shape")[1].as<std::size_t>() || k >= nz)
                return bad("ijk");
            auto cv = (j * nx + i) * nz + k;
            auto dof = c.at("dof").as<std::size_t>();
            if (c.at("cv").as<std::size_t>() != cv || !cvs.insert(cv).second || dof >= n ||
                !dofs.insert(dof).second)
                return bad("cv_dof");
            cells[cv] = c;
        }
        a["cells"] = array();
        for (const auto& c : cells)
            a["cells"].push_back(c);
        a["cv_100"] = nz;
        a["cv_010"] = nx * nz;
    } else
        return bad("operation");
    return {a, false, {}};
}
} // namespace chipcae::mesh::screen_layer_check
