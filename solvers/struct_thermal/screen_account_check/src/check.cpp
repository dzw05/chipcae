#include "screen_account_check/check.hpp"

#include "screen_account_check/fixture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace screen_account_check {
namespace {
using J = Json;
double num(const J& j) {
    return j.as<double>();
}
std::string str(const J& j) {
    return j.as<std::string>();
}
J numbers(const std::vector<double>& a) {
    J out = J::array();
    for (auto x : a)
        out.push_back(x == 0 ? 0.0 : x);
    return out;
}
std::vector<double> values(const J& j) {
    std::vector<double> a;
    for (const auto& x : j.array_range())
        a.push_back(num(x));
    return a;
}
void require(bool ok, const std::string& item) {
    if (!ok)
        throw std::runtime_error(item);
}
void finite(const J& j) {
    if (j.is_number())
        require(std::isfinite(num(j)), "validation.finite");
    if (j.is_array())
        for (const auto& x : j.array_range())
            finite(x);
    if (j.is_object())
        for (const auto& x : j.object_range())
            finite(x.value());
}
std::size_t count(const J& f) {
    std::size_t c = 1;
    for (auto key : {"x", "y", "z"}) {
        const auto& a = f["axes"][key];
        require(a.size() >= 2, "validation.axes");
        for (std::size_t i = 1; i < a.size(); ++i)
            require(num(a[i]) > num(a[i - 1]), "validation.axes");
        require(c <= std::numeric_limits<std::size_t>::max() / (a.size() - 1),
                "validation.overflow");
        c *= a.size() - 1;
    }
    return c;
}
void validate(const J& f) {
    require(str(f["schema"]) == "screen-account-fixture/1", "validation.schema");
    finite(f);
    for (auto pair : {std::pair{"length", "m"},
                      {"power", "W"},
                      {"temperature", "K"},
                      {"conductivity", "W/(m*K)"}})
        require(str(f["units"][pair.first]) == pair.second, "UNIT_MISMATCH");
    count(f);
    require(!f["cells"].empty(), "validation.cells");
    require(!f["tensor"].empty(), "validation.material");
    std::set<std::size_t> ids;
    for (const auto& c : f["cells"].array_range()) {
        require(ids.insert(c["cell_id"].as<std::size_t>()).second, "identity");
        require(num(c["volume"]) > 0, "validation.volume");
        require(c["block_id"].as<std::size_t>() < f["blocks"].size(), "validation.reference");
    }
    for (const auto& b : f["blocks"].array_range())
        require(b["tensor"].as<std::size_t>() < f["tensor"].size(), "validation.material");
}
// Full array fixtures carry explicit CV/DOF maps. Historical scalar probes do not.
void audit(const J& f) {
    const auto& e = f["equation"];
    if (!e.contains("dof_cv"))
        return;
    const auto& cells = f["cells"];
    const auto n = cells.size();
    require(f.contains("layers") && !f["layers"].empty(), "validation.layer");
    require(e.contains("reference") && e["reference"].is_number(), "validation.reference");
    require(e["dof_cv"].size() == n && e["cv_dof"].size() == n, "validation.reference");
    std::set<std::string> ids;
    for (const auto& id : f["die_ids"].array_range())
        require(ids.insert(str(id)).second, "identity");
    for (std::size_t d = 0; d < n; ++d) {
        const auto c = e["dof_cv"][d].as<std::size_t>();
        require(c < n && e["cv_dof"][c].as<std::size_t>() == d, "validation.reference");
    }
    // Source and operator columns are checked together on load audits. Scalar geometry
    // probes deliberately isolate other subsystems and are not complete solved fields.
    const auto item = str(f["requested_item"]);
    if (item.starts_with("source.")) {
        require(count(f) == n, "validation.cells");
        for (std::size_t b = 0; b < f["blocks"].size(); ++b)
            require(f["blocks"][b]["block_id"].as<std::size_t>() == b, "identity");
        for (const auto& t : f["tensor"].array_range()) {
            require(t.size() == 3, "validation.material");
            for (const auto& v : t.array_range())
                require(num(v) > 0, "validation.material");
        }
        std::map<std::string, double> supplied, deposited;
        double qs = 0, qc = 0;
        for (const auto& source : f["sources"].array_range()) {
            qs += num(source["power"]);
            supplied[str(source["die_id"])] += num(source["power"]);
        }
        for (const auto& cell : cells.array_range()) {
            qc += num(cell["Q"]);
            deposited[str(cell["die_id"])] += num(cell["Q"]);
        }
        require(qs == qc, "source.total");
        require(supplied == deposited, "source.per_die");
        require(e["rhs"].size() == n, "operator.rhs");
        for (std::size_t d = 0; d < n; ++d)
            require(e["rhs"][d] == cells[e["dof_cv"][d].as<std::size_t>()]["Q"], "operator.rhs");
        const auto nx = f["axes"]["x"].size() - 1;
        const auto nz = f["axes"]["z"].size() - 1;
        std::size_t face = 0;
        for (std::size_t c = 0; c < n; ++c) {
            const auto i = (c / nz) % nx, j = c / (nx * nz), k = c % nz;
            if (i + 1 == nx)
                continue;
            const auto other = c + nz;
            const double area = (num(f["axes"]["y"][j + 1]) - num(f["axes"]["y"][j])) *
                                (num(f["axes"]["z"][k + 1]) - num(f["axes"]["z"][k]));
            const auto ta =
                f["blocks"][cells[c]["block_id"].as<std::size_t>()]["tensor"].as<std::size_t>();
            const auto tb =
                f["blocks"][cells[other]["block_id"].as<std::size_t>()]["tensor"].as<std::size_t>();
            const double ra = (num(f["axes"]["x"][i + 1]) - num(f["axes"]["x"][i])) /
                              (2 * num(f["tensor"][ta][0]) * area);
            const double rb = (num(f["axes"]["x"][i + 2]) - num(f["axes"]["x"][i + 1])) /
                              (2 * num(f["tensor"][tb][0]) * area);
            require(face < e["gx_W_K"].size() && num(e["gx_W_K"][face++]) == 1 / (ra + rb),
                    "operator.conductance");
        }
    }
}
std::vector<double> balance(const J& f, bool residual) {
    const auto& cells = f["cells"];
    std::vector<double> out(cells.size());
    const auto nx = f["axes"]["x"].size() - 1, nz = f["axes"]["z"].size() - 1;
    const std::array<const char*, 3> axes{"x", "y", "z"};
    const std::array<std::size_t, 3> steps{nz, nx * nz, 1};
    const std::array<std::size_t, 3> sizes{nx, f["axes"]["y"].size() - 1, nz};
    std::array<std::size_t, 3> faces{};
    for (std::size_t c = 0; c < cells.size(); ++c)
        out[c] = -num(cells[c]["Q"]);
    for (std::size_t c = 0; c < cells.size(); ++c) {
        const std::array<std::size_t, 3> at{(c / nz) % nx, c / (nx * nz), c % nz};
        for (std::size_t d = 0; d < 3; ++d) {
            if (at[d] + 1 >= sizes[d] || c + steps[d] >= cells.size())
                continue;
            const auto other = c + steps[d];
            double area = 1;
            for (std::size_t a = 0; a < 3; ++a)
                if (a != d)
                    area *= num(f["axes"][axes[a]][at[a] + 1]) - num(f["axes"][axes[a]][at[a]]);
            const auto ta =
                f["blocks"][cells[c]["block_id"].as<std::size_t>()]["tensor"].as<std::size_t>();
            const auto tb =
                f["blocks"][cells[other]["block_id"].as<std::size_t>()]["tensor"].as<std::size_t>();
            const double ra =
                (num(f["axes"][axes[d]][at[d] + 1]) - num(f["axes"][axes[d]][at[d]])) /
                (2 * num(f["tensor"][ta][d]) * area);
            const double rb =
                (num(f["axes"][axes[d]][at[d] + 2]) - num(f["axes"][axes[d]][at[d] + 1])) /
                (2 * num(f["tensor"][tb][d]) * area);
            if (residual) {
                const auto key = std::array{"gx_W_K", "gy_W_K", "gz_W_K"}[d];
                const auto& e = f["equation"];
                require(e.contains(key) && e[key].is_array() && faces[d] < e[key].size() &&
                            num(e[key][faces[d]]) == 1 / (ra + rb),
                        "operator.conductance");
                ++faces[d];
            }
            const double power = (num(cells[c]["T"]) - num(cells[other]["T"])) / (ra + rb);
            out[c] += power;
            out[other] -= power;
        }
    }
    if (residual) {
        const auto& e = f["equation"];
        require(e["x"].size() == cells.size() && e["rhs"].size() == cells.size(),
                "validation.reference");
        J replay = f;
        for (std::size_t d = 0; d < cells.size(); ++d) {
            const auto c = e["dof_cv"][d].as<std::size_t>();
            replay["cells"][c]["T"] = num(e["x"][d]);
            replay["cells"][c]["Q"] = num(e["rhs"][d]);
            require(num(cells[c]["T"]) == num(e["x"][d]) + num(e["reference"]),
                    "validation.reference");
        }
        const auto applied = balance(replay, false);
        for (std::size_t d = 0; d < cells.size(); ++d)
            out[d] = -applied[e["dof_cv"][d].as<std::size_t>()];
    }
    return out;
}
std::vector<double> moment(const J& f) {
    std::vector<double> m(3);
    for (const auto& c : f["cells"].array_range())
        for (std::size_t d = 0; d < 3; ++d)
            m[d] += num(c["Q"]) * num(c["center"][d]);
    return m;
}
J topology_indices(const J& f) {
    count(f); // Validate dimensions and their product before flattening queries.
    require(f.contains("index_queries") && f["index_queries"].is_array(), "topology.index");
    const std::array<std::size_t, 3> sizes{
        f["axes"]["x"].size() - 1, f["axes"]["y"].size() - 1, f["axes"]["z"].size() - 1};
    J out = J::array();
    for (const auto& q : f["index_queries"].array_range()) {
        require(q.is_array() && q.size() == 3, "topology.index");
        std::array<std::size_t, 3> at{};
        for (std::size_t d = 0; d < 3; ++d) {
            require(q[d].is_uint64() || (q[d].is_int64() && q[d].as<std::int64_t>() >= 0),
                    "topology.index");
            require(q[d].as<std::uint64_t>() < sizes[d], "topology.index");
            at[d] = q[d].as<std::size_t>();
        }
        out.push_back((at[1] * sizes[0] + at[0]) * sizes[2] + at[2]);
    }
    return out;
}
// Mutations represent independent supplied audit columns, compared to reconstructed values.
void mutation(const J& f) {
    const auto& m = f["mutation"];
    const auto key = str(m["field"]);
    const auto& v = m["value"];
    if (key == "units")
        require(v == f["units"], "UNIT_MISMATCH");
    else if (key == "sources")
        require(v == f["sources"], "source.total");
    else if (key == "die_ids" || key == "cell_ids") {
        std::set<std::string> ids;
        for (const auto& x : v.array_range())
            require(ids.insert(x.to_string()).second, "identity");
    } else if (key == "Q") {
        require(v.size() == f["cells"].size(), "source.total");
        for (std::size_t i = 0; i < v.size(); ++i)
            require(v[i] == f["cells"][i]["Q"], "source.total");
    } else if (key == "source_die_ids") {
        require(v.is_array() && v.size() == f["sources"].size(), "source.per_die");
        std::map<std::string, double> supplied, deposited;
        for (std::size_t i = 0; i < v.size(); ++i)
            supplied[str(v[i])] += num(f["sources"][i]["power"]);
        for (const auto& cell : f["cells"].array_range())
            deposited[str(cell["die_id"])] += num(cell["Q"]);
        require(supplied == deposited, "source.per_die");
    } else if (key == "load_moment")
        require(v == numbers(moment(f)), "source.load_moment");
    else if (key == "rhs")
        require(v == f["equation"]["rhs"], "operator.rhs");
    else if (key == "face_outward")
        require(num(v[0]) == -num(v[1]), "face.direction");
    else if (key == "internal_outward")
        require(num(v[0]) + num(v[1]) == 0, "face.jump");
    else if (key == "cell_balance") {
        for (const auto& x : v.array_range())
            require(num(x) == 0, "balance.local");
    } else if (key == "reported_peak") {
        double peak = -std::numeric_limits<double>::infinity();
        for (const auto& c : f["cells"].array_range())
            peak = std::max(peak, num(c["T"]));
        require(num(v) == peak, "readout.peak");
    } else if (key == "gx_W_K") {
        const double dx = num(f["axes"]["x"][1]) - num(f["axes"]["x"][0]);
        const double area = (num(f["axes"]["y"][1]) - num(f["axes"]["y"][0])) *
                            (num(f["axes"]["z"][1]) - num(f["axes"]["z"][0]));
        require(num(v[0]) == num(f["tensor"][0][0]) * area / dx, "operator.conductance");
    } else if (key == "layers")
        require(!v.empty(), "validation.layer");
    else if (key == "tensor")
        require(!v.empty(), "validation.material");
    else if (key == "reference")
        require(!v.is_null(), "validation.reference");
    else if (key == "cells")
        require(!v.empty(), "validation.cells");
    else if (key == "T_bits") {
        const auto bits = std::stoull(str(v), nullptr, 16);
        require((bits & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL, "validation.finite");
    } else if (key == "volume")
        require(num(v) > 0, "validation.volume");
    else if (key == "dimensions") {
        std::size_t n = 1;
        for (const auto& x : v.array_range()) {
            auto d = x.as<std::size_t>();
            require(d > 0 && n <= std::numeric_limits<std::size_t>::max() / d,
                    "validation.overflow");
            n *= d;
        }
    } else if (key == "dof_cv") {
        for (const auto& x : v.array_range())
            require(x.as<std::size_t>() < f["cells"].size(), "validation.reference");
    } else if (key == "index_values")
        require(v == topology_indices(f), "topology.index");
    else
        throw std::runtime_error("validation.unknown_mutation");
}
J compute(const J& f, const std::string& item) {
    const auto& cells = f["cells"];
    if (item == "source.total") {
        double q = 0;
        for (const auto& s : f["sources"].array_range())
            q += num(s["power"]);
        return q;
    }
    if (item == "source.load_moment")
        return numbers(moment(f));
    if (item == "source.background") {
        J a = J::array();
        for (const auto& s : f["sources"].array_range())
            if (str(s["kind"]) == "background")
                a.push_back(s["power"]);
        return a;
    }
    if (item == "constant.flux") {
        const auto nx = f["axes"]["x"].size() - 1, nz = f["axes"]["z"].size() - 1;
        const std::array<std::size_t, 3> sizes{nx, f["axes"]["y"].size() - 1, nz};
        const std::array<std::size_t, 3> steps{nz, nx * nz, 1};
        std::vector<double> flux(3);
        std::array<std::size_t, 3> samples{};
        for (std::size_t c = 0; c < cells.size(); ++c) {
            const std::array<std::size_t, 3> at{(c / nz) % nx, c / (nx * nz), c % nz};
            for (std::size_t d = 0; d < 3; ++d)
                if (at[d] + 1 < sizes[d] && c + steps[d] < cells.size()) {
                    const auto& other = cells[c + steps[d]];
                    const auto ta = f["blocks"][cells[c]["block_id"].as<std::size_t>()]["tensor"]
                                        .as<std::size_t>();
                    const auto tb = f["blocks"][other["block_id"].as<std::size_t>()]["tensor"]
                                        .as<std::size_t>();
                    const double distance = num(other["center"][d]) - num(cells[c]["center"][d]);
                    const double k =
                        2 / (1 / num(f["tensor"][ta][d]) + 1 / num(f["tensor"][tb][d]));
                    flux[d] += -k * (num(other["T"]) - num(cells[c]["T"])) / distance;
                    ++samples[d];
                }
        }
        for (std::size_t d = 0; d < 3; ++d)
            if (samples[d])
                flux[d] /= static_cast<double>(samples[d]);
        return numbers(flux);
    }
    if (item == "constant.cell_balance" || item == "constant.original_residual") {
        if (f["equation"].contains("dof_cv"))
            return numbers(balance(f, item == "constant.original_residual"));
        // Historical /1 scalar probes declare the isolated source field separately.
        J isolated = f;
        for (auto& c : isolated["cells"].array_range())
            c["Q"] = f["field"]["Q"];
        return numbers(balance(isolated, false));
    }
    if (item == "affine.fourier" || item == "affine.side_power") {
        const auto axis = str(f["field"]["axis"]);
        const std::size_t d = axis == "x" ? 0 : axis == "y" ? 1 : 2;
        double q = -num(f["tensor"][0][d]) * num(f["field"]["gradient"]);
        if (item == "affine.fourier")
            return q;
        const std::array axes{"x", "y", "z"};
        for (std::size_t tangent = 0; tangent < 3; ++tangent)
            if (tangent != d)
                q *= num(f["axes"][axes[tangent]][f["axes"][axes[tangent]].size() - 1]) -
                     num(f["axes"][axes[tangent]][0]);
        require(std::isfinite(q), "validation.finite");
        std::vector<double> sides(6);
        sides[2 * d] = -q;
        sides[2 * d + 1] = q;
        if (f.contains("face_outward"))
            require(f["face_outward"] == numbers(sides), "face.direction");
        return numbers(sides);
    }
    if (item == "robin.series") {
        const double area = (num(f["axes"]["x"][1]) - num(f["axes"]["x"][0])) *
                            (num(f["axes"]["y"][1]) - num(f["axes"]["y"][0]));
        double g =
            2 * area * num(f["tensor"][0][2]) / (num(f["axes"]["z"][1]) - num(f["axes"]["z"][0]));
        double h = area * num(f["boundary"]["top_h"]), t = num(f["boundary"]["cell_T"]),
               a = num(f["boundary"]["ambient_T"]);
        J r;
        r["B"] = 1 / (1 / g + 1 / h);
        r["face_T"] = (g * t + h * a) / (g + h);
        r["outward"] = g * (t - num(r["face_T"]));
        return r;
    }
    if (item == "eccentric.moments") {
        auto b = values(f["spot"]["bounds"]);
        require(b.size() == 6, "validation.reference");
        double q = num(f["spot"]["power"]);
        std::vector<double> gm(3), lm(3);
        for (std::size_t d = 0; d < 3; ++d) {
            gm[d] = q * (b[2 * d] + b[2 * d + 1]) / 2;
        }
        const std::array axes{"x", "y", "z"};
        const auto nx = f["axes"]["x"].size() - 1;
        const auto nz = f["axes"]["z"].size() - 1;
        double spot_volume = 1;
        for (std::size_t d = 0; d < 3; ++d) {
            require(b[2 * d] < b[2 * d + 1] && b[2 * d] >= num(f["axes"][axes[d]][0]) &&
                        b[2 * d + 1] <= num(f["axes"][axes[d]][f["axes"][axes[d]].size() - 1]),
                    "validation.source");
            spot_volume *= b[2 * d + 1] - b[2 * d];
        }
        for (std::size_t c = 0; c < cells.size(); ++c) {
            const std::array at{(c / nz) % nx, c / (nx * nz), c % nz};
            double volume = 1;
            for (std::size_t d = 0; d < 3; ++d)
                volume *= std::max(0.0,
                                   std::min(b[2 * d + 1], num(f["axes"][axes[d]][at[d] + 1])) -
                                       std::max(b[2 * d], num(f["axes"][axes[d]][at[d]])));
            for (std::size_t d = 0; d < 3; ++d)
                lm[d] += q * volume / spot_volume * num(cells[c]["center"][d]);
        }
        J r;
        r["geometry"] = numbers(gm);
        r["load"] = numbers(lm);
        return r;
    }
    if (item == "overlap.power") {
        double q = 0;
        for (const auto& x : f["spot_power"].array_range())
            q += num(x);
        return q;
    }
    if (item == "overlap.outside") {
        std::vector<std::pair<double, double>> intervals;
        for (const auto& s : f["spots"].array_range())
            intervals.emplace_back(num(s[0]), num(s[1]));
        std::sort(intervals.begin(), intervals.end());
        double end = num(f["domain"][0]), covered = 0;
        for (auto [lo, hi] : intervals) {
            covered += std::max(0.0, hi - std::max(lo, end));
            end = std::max(end, hi);
        }
        return num(f["domain"][1]) - num(f["domain"][0]) - covered;
    }
    if (item.starts_with("readout.") || item == "zero_source.readout") {
        double sum = 0, vol = 0, peak = -std::numeric_limits<double>::infinity();
        std::size_t best = 0;
        J candidates = J::array();
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const auto& c = cells[i];
            if (f.contains("selected_die") && c["die_id"] != f["selected_die"])
                continue;
            if (item == "readout.outside_spot_peak" && f.contains("spots")) {
                bool covered = false;
                for (const auto& spot : f["spots"].array_range()) {
                    require(spot.size() == 2 || spot.size() == 6, "validation.reference");
                    bool inside = true;
                    for (std::size_t d = 0; d < spot.size() / 2; ++d) {
                        const double x = num(c["center"][d]);
                        inside = inside && x >= num(spot[2 * d]) && x < num(spot[2 * d + 1]);
                    }
                    covered = covered || inside;
                }
                if (covered)
                    continue;
            }
            double t = num(c["T"]), v = num(c["volume"]);
            sum += v * t;
            vol += v;
            candidates.push_back(c["cell_id"]);
            if (t > peak) {
                peak = t;
                best = i;
            }
        }
        require(!candidates.empty(), "POINT_MISSING");
        require(std::isfinite(sum) && std::isfinite(vol) && std::isfinite(sum / vol),
                "validation.finite");
        if (item == "readout.mean")
            return sum / vol;
        if (item == "readout.new_peak")
            return cells[best]["cell_id"];
        if (item == "readout.original_hotspot") {
            require(str(f["probe"]["read_method"]) == "cv-cell/1", "readout.method");
            for (const auto& c : cells.array_range())
                if (c["center"] == f["probe"]["coordinates"] &&
                    c["die_id"] == f["probe"]["material_side"])
                    return c["T"];
            throw std::runtime_error("POINT_MISSING");
        }
        if (item == "zero_source.readout") {
            J r;
            r["mean"] = sum / vol;
            r["peak"] = peak;
            r["volume"] = vol;
            r["candidates"] = candidates;
            return r;
        }
        require(!candidates.empty(), "POINT_MISSING");
        return peak;
    }
    if (item == "neighbors.ids") {
        std::set<std::string> neighbors;
        const auto nx = f["axes"]["x"].size() - 1, nz = f["axes"]["z"].size() - 1;
        const std::array<std::size_t, 3> steps{nz, nx * nz, 1};
        for (std::size_t c = 0; c < cells.size(); ++c)
            for (std::size_t d = 0; d < 3; ++d) {
                const auto step = steps[d];
                if ((d != 2 || c % nz + 1 < nz) && (d != 0 || (c / nz) % nx + 1 < nx) &&
                    c + step < cells.size() && cells[c]["die_id"] != cells[c + step]["die_id"]) {
                    if (cells[c]["die_id"] == f["selected_die"])
                        neighbors.insert(str(cells[c + step]["die_id"]));
                    if (cells[c + step]["die_id"] == f["selected_die"])
                        neighbors.insert(str(cells[c]["die_id"]));
                }
            }
        J a = J::array();
        for (const auto& id : neighbors)
            a.push_back(id);
        return a;
    }
    if (item == "identifiers.case_sensitive") {
        std::set<std::string> ids;
        for (const auto& id : f["die_ids"].array_range())
            require(ids.insert(str(id)).second, "identity");
        J a = J::array();
        for (const auto& id : ids)
            a.push_back(id);
        return a;
    }
    if (item == "empty.spots" || item == "empty.refinements")
        return cells.size();
    if (item == "peak.tie_order") {
        std::vector<std::size_t> ids;
        for (const auto& id : f["selected_cells"].array_range())
            ids.push_back(id.as<std::size_t>());
        std::stable_sort(ids.begin(), ids.end(), [&](auto a, auto b) {
            double ta = num(f["temperatures"][a]), tb = num(f["temperatures"][b]);
            return ta != tb ? ta > tb : a < b;
        });
        J a = J::array();
        for (auto id : ids)
            a.push_back(id);
        return a;
    }
    if (item == "index.non_square")
        return topology_indices(f);
    if (item.starts_with("gate.")) {
        const auto& g = f["gate"];
        auto name = str(g["name"]);
        double t = name == "relative"   ? 3e-10
                   : name == "global_W" ? 1e-9
                   : name == "cell_W"   ? 1e-8
                                        : 1e-12;
        double v = std::abs(num(g["value"]));
        bool pass = (name == "relative" || name == "brief_residual") ? v <= t : v < t;
        return pass ? J("PASS") : J("FAIL");
    }
    if (item.starts_with("evidence."))
        return "UNVERIFIED";
    if (item == "cost.solver_calls")
        return 0;
    if (item == "cost.retain_baseline")
        return true;
    if (item == "eligibility")
        return false;
    throw std::runtime_error("validation.unknown_item");
}
} // namespace
void canonical_numbers(Json& value) {
    if (value.is_double()) {
        const double x = value.as<double>();
        if (std::isfinite(x) && std::trunc(x) == x && std::abs(x) < 9007199254740992.0 &&
            !(x == 0 && std::signbit(x)))
            value = static_cast<std::int64_t>(x);
    } else if (value.is_array()) {
        for (auto& x : value.array_range())
            canonical_numbers(x);
    } else if (value.is_object()) {
        for (auto& x : value.object_range())
            canonical_numbers(x.value());
    }
}
Report check(const Json& f) {
    if (f.contains("schema") && f["schema"] == Json("screen-account-fixture/2"))
        return check_arrays(f);
    J out;
    out["implementation"] = J::array();
    Accounting evidence;
    evidence.quantities = J::object();
    out["engineering"] = make_report(f, evidence).value["engineering"];
    out["eligible"] = false;
    out["retain_baseline"] = true;
    out["solver_calls"] = 0;
    J row;
    row["case_id"] = f.contains("case_id") ? f["case_id"] : J("parse");
    row["expected"] = f.contains("reference_result") ? f["reference_result"] : J::null();
    row["missing_reason"] = "";
    bool rejected = false;
    const auto item = f.contains("requested_item") ? str(f["requested_item"]) : "parse";
    try {
        validate(f);
        if (f.contains("native_exit"))
            require(f["native_exit"] == J(0), "validation.native_exit");
        audit(f);
        if (f.contains("mutation"))
            mutation(f);
        row["actual"] = compute(f, item);
        finite(row["actual"]);
        row["expected"] = f.contains("reference_result") ? f["reference_result"] : J::null();
        const bool mismatch =
            f.contains("reference_result") && row["actual"] != f["reference_result"];
        row["status"] = mismatch ? "FAIL" : "PASS";
        if (mismatch) {
            row["diagnostic"] = "reference.mismatch";
            rejected = true;
        }
    } catch (const std::exception& e) {
        rejected = true;
        row["actual"] = "REJECT";

        row["diagnostic"] = e.what();
        row["status"] = "FAIL";
    }
    if (item.starts_with("evidence.")) {
        if (rejected)
            out["implementation"].push_back(row);
        row["status"] = "UNVERIFIED";
        row["missing_reason"] = "missing independent evidence: " + str(f["missing_evidence"]);
        row["owner"] = "Zhiwei";
        row["source"] = "I25@3.2 audit-data sections 5.2–7";
        out["engineering"].push_back(row);
    } else
        out["implementation"].push_back(row);
    canonical_numbers(out);
    return {out, rejected};
}
} // namespace screen_account_check
