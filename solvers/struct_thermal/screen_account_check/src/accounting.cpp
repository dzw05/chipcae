#include "screen_account_check/fixture.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>

namespace screen_account_check {
namespace {
void need(bool ok, const char* code) {
    if (!ok)
        throw std::runtime_error(code);
}
void finite(const Json& value) {
    if (value.is_number())
        need(std::isfinite(value.as<double>()), "validation.finite");
    else if (value.is_array())
        for (const auto& v : value.array_range())
            finite(v);
    else if (value.is_object())
        for (const auto& v : value.object_range())
            finite(v.value());
}
double number(const Json& v) {
    return v.as<double>();
}
std::size_t index(const Json& v) {
    need(v.is_int64() || v.is_uint64(), "validation.integer");
    if (v.is_int64())
        need(v.as<std::int64_t>() >= 0, "validation.integer");
    return v.as<std::size_t>();
}
Json array(std::span<const double> values) {
    auto out = Json::array();
    for (auto v : values) {
        need(std::isfinite(v), "validation.finite");
        out.push_back(v == 0 ? 0.0 : v);
    }
    return out;
}
std::array<std::size_t, 3> coordinates(const Fixture& f, std::size_t c) {
    return {(c / f.sizes[2]) % f.sizes[0], c / (f.sizes[0] * f.sizes[2]), c % f.sizes[2]};
}
double area(const Fixture& f, const std::array<std::size_t, 3>& at, std::size_t normal) {
    double a = 1;
    for (std::size_t d = 0; d < 3; ++d)
        if (d != normal)
            a *= f.axes[d][at[d] + 1] - f.axes[d][at[d]];
    return a;
}
double half(const Fixture& f, std::size_t c, std::size_t d) {
    const auto at = coordinates(f, c);
    return 2 * area(f, at, d) * f.tensors[f.blocks[f.cells[c].block].tensor][d] /
           (f.axes[d][at[d] + 1] - f.axes[d][at[d]]);
}
void equal(Accounting& a, const std::string& key, const Json& expected, const Json& actual) {
    finite(expected);
    finite(actual);
    // /2 is a synthetic exact construction only. No engineering epsilon is inferred.
    a.findings.push_back({key, expected, actual, expected == actual ? "PASS" : "FAIL", ""});
    if (expected != actual)
        throw std::runtime_error(key);
}
} // namespace
void account(const Fixture& f, Accounting& a) {
    a.quantities = Json::object();
    const auto cells = f.cell_view();
    const auto n = cells.size();
    const auto& input = f.input;
    std::vector<double> deposited(n, 0);
    const auto& sources = input.at("sources");
    const auto& parts = input.at("source_parts");
    need(sources.is_array() && parts.is_array(), "validation.shape");
    double total_source = 0;
    std::set<std::string> source_ids;
    for (const auto& s : sources.array_range()) {
        need(source_ids.insert(s.at("source_id").as<std::string>()).second, "identity");
        total_source += number(s.at("power"));
    }
    if (sources.empty()) {
        need(parts.empty(), "source.total");
        for (const auto& c : cells)
            need(c.power == 0, "source.total");
    }
    std::map<std::pair<std::size_t, std::size_t>, const Json*> supplied;
    for (const auto& p : parts.array_range()) {
        const auto s = index(p.at("source")), c = index(p.at("cv"));
        need(s < sources.size() && c < n, "validation.reference");
        need(supplied.emplace(std::pair{s, c}, &p).second, "identity");
    }
    Json source_rows = Json::array();
    std::array<double, 3> package_geometry{}, package_load{};
    std::size_t matched = 0;
    for (std::size_t s = 0; s < sources.size(); ++s) {
        const auto& src = sources[s];
        const auto kind = src.at("kind").as<std::string>();
        need(kind == "spot" || kind == "background", "validation.source");
        need(src.at("bounds").is_array() && src["bounds"].size() == 6, "validation.shape");
        std::array<double, 6> bounds{};
        for (std::size_t d = 0; d < 3; ++d) {
            bounds[2 * d] = number(src["bounds"][2 * d]);
            bounds[2 * d + 1] = number(src["bounds"][2 * d + 1]);
            need(bounds[2 * d] < bounds[2 * d + 1] && bounds[2 * d] >= f.axes[d].front() &&
                     bounds[2 * d + 1] <= f.axes[d].back(),
                 "validation.source");
        }
        const auto die = src.at("die_id").as<std::string>();
        need(std::any_of(cells.begin(), cells.end(), [&](const auto& c) { return c.die == die; }),
             "source.per_die");
        struct Intersection {
            std::size_t cv;
            double volume;
            std::array<double, 3> center;
        };
        std::vector<Intersection> intersections;
        double volume = 0;
        for (std::size_t c = 0; c < n; ++c) {
            const auto at = coordinates(f, c);
            Intersection intersection{c, 1, {}};
            for (std::size_t d = 0; d < 3; ++d) {
                const double lo = std::max(bounds[2 * d], f.axes[d][at[d]]);
                const double hi = std::min(bounds[2 * d + 1], f.axes[d][at[d] + 1]);
                intersection.volume *= std::max(0.0, hi - lo);
                intersection.center[d] = (lo + hi) / 2;
            }
            if (intersection.volume > 0) {
                need(cells[c].die == die, "validation.source");
                volume += intersection.volume;
                intersections.push_back(intersection);
            }
        }
        need(volume > 0, "source.decomposition");
        std::array<double, 3> geometry{}, load{};
        double integrated = 0;
        for (const auto& intersection : intersections) {
            const auto c = intersection.cv;
            const auto found = supplied.find({s, c});
            need(found != supplied.end(), "source.decomposition");
            ++matched;
            const auto& p = *found->second;
            const double power = number(src["power"]) * intersection.volume / volume;
            equal(a, "source.volume", intersection.volume, p.at("volume"));
            equal(a, "source.power", power, p.at("power"));
            std::array<double, 3> gm{}, lm{};
            for (std::size_t d = 0; d < 3; ++d) {
                gm[d] = power * intersection.center[d];
                lm[d] = power * cells[c].center[d];
                geometry[d] += gm[d];
                load[d] += lm[d];
            }
            equal(a, "source.geometry_moment", array(gm), p.at("geometry_moment"));
            equal(a, "source.load_moment", array(lm), p.at("load_moment"));
            integrated += number(p["power"]);
            deposited[c] += number(p["power"]);
        }
        equal(a, "source.total", src["power"], integrated);
        Json row;
        row["source_id"] = src["source_id"];
        row["power"] = integrated;
        row["geometry_moment"] = array(geometry);
        row["load_moment"] = array(load);
        source_rows.push_back(row);
        for (std::size_t d = 0; d < 3; ++d) {
            package_geometry[d] += geometry[d];
            package_load[d] += load[d];
        }
    }
    need(matched == supplied.size(), "source.decomposition");
    for (std::size_t c = 0; c < n; ++c)
        equal(a, "source.per_cv", deposited[c], cells[c].power);
    need(std::isfinite(total_source), "validation.finite");
    a.quantities["source_total"] = total_source;
    a.quantities["sources"] = source_rows;
    a.quantities["geometry_moment"] = array(package_geometry);
    a.quantities["load_moment"] = array(package_load);
    std::vector<double> outside(n);
    for (std::size_t c = 0; c < n; ++c) {
        const auto at = coordinates(f, c);
        std::array<std::vector<double>, 3> cuts;
        for (std::size_t d = 0; d < 3; ++d) {
            cuts[d] = {f.axes[d][at[d]], f.axes[d][at[d] + 1]};
            for (const auto& source : sources.array_range()) {
                if (source["die_id"] != Json(cells[c].die) || source["kind"] != Json("spot"))
                    continue;
                for (std::size_t end = 0; end < 2; ++end) {
                    const double x = number(source["bounds"][2 * d + end]);
                    if (x > cuts[d][0] && x < cuts[d][1])
                        cuts[d].push_back(x);
                }
            }
            std::sort(cuts[d].begin(), cuts[d].end());
            cuts[d].erase(std::unique(cuts[d].begin(), cuts[d].end()), cuts[d].end());
        }
        for (std::size_t i = 1; i < cuts[0].size(); ++i)
            for (std::size_t j = 1; j < cuts[1].size(); ++j)
                for (std::size_t k = 1; k < cuts[2].size(); ++k) {
                    const std::array<std::size_t, 3> p{i, j, k};
                    bool covered = false;
                    for (const auto& source : sources.array_range()) {
                        if (source["die_id"] != Json(cells[c].die) ||
                            source["kind"] != Json("spot"))
                            continue;
                        bool inside = true;
                        for (std::size_t d = 0; d < 3; ++d) {
                            const double mid = (cuts[d][p[d] - 1] + cuts[d][p[d]]) / 2;
                            inside = inside && mid >= number(source["bounds"][2 * d]) &&
                                     mid < number(source["bounds"][2 * d + 1]);
                        }
                        covered = covered || inside;
                    }
                    if (!covered) {
                        double v = 1;
                        for (std::size_t d = 0; d < 3; ++d)
                            v *= cuts[d][p[d]] - cuts[d][p[d] - 1];
                        outside[c] += v;
                    }
                }
    }
    a.quantities["outside_volume"] = array(outside);
    if (input.contains("native_exit"))
        need(input["native_exit"] == Json(0), "validation.native_exit");
    const std::array<std::size_t, 3> steps{f.sizes[2], f.sizes[0] * f.sizes[2], 1};
    for (std::size_t c = 0; c < n; ++c) {
        const auto at = coordinates(f, c);
        for (std::size_t d = 0; d < 3; ++d) {
            double g = 0;
            if (at[d] + 1 < f.sizes[d])
                g = 1 / (1 / half(f, c, d) + 1 / half(f, c + steps[d], d));
            equal(a, "operator.conductance", g, f.conductance[d][c]);
        }
    }
    const auto& conditions = input.at("boundary_conditions");
    need(conditions.is_array() && conditions.size() == 6, "validation.shape");
    const auto& boundaries = input["equation"].at("boundaries");
    need(boundaries.is_array(), "validation.shape");
    std::map<std::pair<std::size_t, std::size_t>, const Json*> btable;
    std::pair<std::size_t, std::size_t> previous{};
    bool first = true;
    for (const auto& b : boundaries.array_range()) {
        const auto c = index(b.at("cv")), side = index(b.at("side"));
        need(c < n && side >= 1 && side <= 6, "validation.reference");
        const std::pair key{c, side};
        need(first || previous < key, "identity");
        first = false;
        previous = key;
        need(btable.emplace(key, &b).second, "identity");
    }
    std::vector<std::array<double, 6>> boundary_diag(n), boundary_rhs(n), boundary_power(n);
    std::array<double, 6> side_power{};
    std::size_t boundary_count = 0;
    Json faces = Json::array();
    for (std::size_t c = 0; c < n; ++c) {
        const auto at = coordinates(f, c);
        for (std::size_t side = 1; side <= 6; ++side) {
            const auto d = (side - 1) / 2;
            if (at[d] != (side % 2 ? 0 : f.sizes[d] - 1))
                continue;
            ++boundary_count;
            const auto found = btable.find({c, side});
            need(found != btable.end(), "operator.boundary");
            const auto& bc = conditions[side - 1];
            const auto kind = bc.at("kind").as<std::string>();
            double b = 0, r = 0, face_t = cells[c].temperature;
            const auto g = half(f, c, d);
            if (kind == "dirichlet") {
                face_t = number(bc.at("temperature"));
                b = g;
                r = b * (face_t - f.reference);
            } else if (kind == "robin") {
                const double h = number(bc.at("h")) * area(f, at, d),
                             ambient = number(bc.at("ambient"));
                need(h > 0, "validation.boundary");
                b = 1 / (1 / g + 1 / h);
                r = b * (ambient - f.reference);
                face_t = (g * cells[c].temperature + h * ambient) / (g + h);
            } else
                need(kind == "insulated", "validation.boundary");
            equal(a, "operator.boundary", b, found->second->at("diag"));
            equal(a, "operator.boundary", r, found->second->at("rhs"));
            boundary_diag[c][side - 1] = b;
            boundary_rhs[c][side - 1] = r;
            const auto power = g * (cells[c].temperature - face_t);
            boundary_power[c][side - 1] = power;
            side_power[side - 1] += power;
            need(std::isfinite(side_power[side - 1]) && std::isfinite(power) &&
                     std::isfinite(face_t),
                 "validation.finite");
            Json row;
            row["cv"] = c;
            row["side"] = side;
            row["area"] = area(f, at, d);
            row["face_T"] = face_t;
            row["outward"] = power;
            faces.push_back(row);
        }
    }
    need(boundary_count == boundaries.size(), "operator.boundary");
    std::vector<double> local(n), residual(n);
    Json internal = Json::array();
    // Each side is independently recovered; the hi value is never copied with a sign flip.
    for (std::size_t d = 0; d < 3; ++d)
        for (std::size_t c = 0; c < n; ++c) {
            const auto at = coordinates(f, c);
            if (at[d] + 1 == f.sizes[d])
                continue;
            const auto other = c + steps[d];
            const double g1 = half(f, c, d), g2 = half(f, other, d);
            const double tf = (g1 * f.x[f.cv_dof[c]] + g2 * f.x[f.cv_dof[other]]) / (g1 + g2);
            const double lo = g1 * (f.x[f.cv_dof[c]] - tf), hi = g2 * (f.x[f.cv_dof[other]] - tf);
            equal(a, "face.jump", 0.0, lo + hi);
            local[c] += lo;
            local[other] += hi;
            Json row;
            row["lo"] = cells[c].id;
            row["hi"] = cells[other].id;
            row["face_T"] = tf + f.reference;
            row["out_lo"] = lo;
            row["out_hi"] = hi;
            internal.push_back(row);
        }
    // Apply the actual recorded direction order, without assembling a replacement CSR.
    const auto& order = input["equation"]["order"];
    for (std::size_t row = 0; row < n; ++row) {
        const auto c = f.dof_cv[row];
        const auto at = coordinates(f, c);
        double ax = 0, rhs = cells[c].power;
        for (const auto& direction : order.array_range()) {
            const auto dir = direction.as<std::string>();
            const std::size_t d = dir[0] == 'x' ? 0 : dir[0] == 'y' ? 1 : 2;
            const bool positive = dir[1] == '+';
            const auto side = 2 * d + (positive ? 1 : 0);
            const bool has_neighbor = positive ? at[d] + 1 < f.sizes[d] : at[d] > 0;
            if (has_neighbor) {
                const auto neighbor = positive ? c + steps[d] : c - steps[d];
                const auto g = f.conductance[d][positive ? c : neighbor];
                ax += g * (f.x[row] - f.x[f.cv_dof[neighbor]]);
            } else {
                ax += boundary_diag[c][side] * f.x[row];
                rhs += boundary_rhs[c][side];
            }
        }
        equal(a, "operator.rhs", rhs, f.rhs[row]);
        residual[row] = f.rhs[row] - ax;
        local[c] -= cells[c].power;
        for (auto v : boundary_power[c])
            local[c] += v;
    }
    a.quantities["cell_balance"] = array(local);
    a.quantities["original_residual"] = array(residual);
    a.quantities["side_power"] = array(side_power);
    a.quantities["faces"] = faces;
    a.quantities["internal_faces"] = internal;
    // Supplied recovery columns are optional, but always checked on the normal path.
    if (input.contains("face_outward"))
        equal(a, "face.direction", array(side_power), input["face_outward"]);
    if (input.contains("internal_outward")) {
        Json actual = Json::array();
        for (const auto& face : internal.array_range()) {
            actual.push_back(face["out_lo"]);
            actual.push_back(face["out_hi"]);
        }
        equal(a, "face.jump", actual, input["internal_outward"]);
    }
    Json readouts = Json::array();
    std::set<std::string> dies;
    for (const auto& c : cells)
        dies.insert(c.die);
    for (const auto& die : dies) {
        double volume = 0, sum = 0, peak = -INFINITY, power = 0;
        for (const auto& c : cells)
            if (c.die == die) {
                volume += c.volume;
                sum += c.volume * c.temperature;
                peak = std::max(peak, c.temperature);
                power += c.power;
                need(std::isfinite(volume) && std::isfinite(sum) && std::isfinite(power),
                     "validation.finite");
            }
        const double mean = sum / volume;
        need(std::isfinite(mean) && std::isfinite(peak), "validation.finite");
        Json candidates = Json::array();
        std::vector<std::size_t> peak_ids;
        std::set<std::string> neighbors;
        for (std::size_t c = 0; c < n; ++c) {
            if (cells[c].die == die && cells[c].temperature == peak)
                peak_ids.push_back(cells[c].id);
            const auto at = coordinates(f, c);
            for (std::size_t d = 0; d < 3; ++d)
                if (at[d] + 1 < f.sizes[d]) {
                    const auto other = c + steps[d];
                    if (cells[c].die == die && cells[other].die != die)
                        neighbors.insert(cells[other].die);
                    if (cells[other].die == die && cells[c].die != die)
                        neighbors.insert(cells[c].die);
                }
        }
        std::sort(peak_ids.begin(), peak_ids.end());
        for (const auto id : peak_ids)
            candidates.push_back(id);
        Json r;
        r["new_peak"] = candidates[0];
        double outside_peak = -INFINITY;
        for (std::size_t c = 0; c < n; ++c)
            if (cells[c].die == die && outside[c] > 0)
                outside_peak = std::max(outside_peak, cells[c].temperature);
        r["outside_spot_peak"] = std::isfinite(outside_peak) ? Json(outside_peak) : Json::null();
        r["die_id"] = die;
        r["volume"] = volume;
        r["power"] = power;
        r["mean"] = mean;
        r["peak"] = peak;
        r["candidates"] = candidates;
        r["neighbors"] = Json::array();
        for (const auto& neighbor : neighbors)
            r["neighbors"].push_back(neighbor);
        readouts.push_back(r);
    }
    a.quantities["dies"] = readouts;
    if (input.contains("probe")) {
        const auto& probe = input["probe"];
        need(probe.at("read_method") == Json("cv-cell/1"), "readout.method");
        bool found = false;
        for (const auto& c : cells)
            if (c.die == probe.at("material_side").as<std::string>() &&
                array(c.center) == probe.at("coordinates")) {
                a.quantities["original_hotspot"] = c.temperature;
                found = true;
            }
        need(found, "POINT_MISSING");
    }
    if (input.contains("reported_peak")) {
        double peak = -INFINITY;
        for (const auto& c : cells)
            peak = std::max(peak, c.temperature);
        equal(a, "readout.peak", peak, input["reported_peak"]);
    }
    for (auto v : local)
        equal(a, "balance.local", 0.0, v);
    for (auto v : residual)
        equal(a, "operator.residual", 0.0, v);
    finite(a.quantities);
}
} // namespace screen_account_check
