#include "chipcae/coupling/external_field.hpp"
#include "chipcae/jobmgr/local_paths.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <jsoncons/json.hpp>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>

namespace chipcae::coupling::external_field {
namespace {
using J = jsoncons::json;
void require(bool ok, const std::string& where, const std::string& reason) {
    if (!ok)
        throw std::runtime_error(where + ": " + reason);
}
std::string verified(const std::filesystem::path& path, const std::string& expected) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), path.string(), "cannot open");
    std::string bytes{std::istreambuf_iterator<char>(in), {}};
    require(!in.bad(), path.string(), "read failed");
    require(jobmgr::sha256_hex(bytes) == expected, path.string(), "SHA-256 mismatch");
    return bytes;
}
std::size_t index(const J& j, const std::string& where) {
    const double v = j.as<double>();
    require(std::isfinite(v) && v >= 0 && std::floor(v) == v &&
                v < static_cast<double>(std::numeric_limits<std::size_t>::max()),
            where,
            "invalid integer");
    return static_cast<std::size_t>(v);
}
double number(const std::string& s) {
    std::size_t used = 0;
    double v = std::stod(s, &used);
    if (used != s.size())
        throw std::runtime_error("invalid numeric token");
    return v;
}
} // namespace
Result read(const Request& r) {
    std::string where = r.thermal_json.string();
    try {
        auto bytes = verified(r.thermal_json, r.thermal_sha256);
        auto csv = verified(r.temperature_csv, r.temperature_sha256);
        verified(r.target_mesh, r.target_sha256);
        J j = J::parse(bytes);
        require(j.at("axis_order") == J::parse(R"(["x","y","z"])"), where, "axis order");
        require(j.at("coordinate_unit").as<std::string>() == "m", where, "coordinate unit");
        if (j.contains("temperature_unit"))
            require(j.at("temperature_unit").as<std::string>() == "K", where, "temperature unit");
        require(j.at("cv_id_formula").as<std::string>() == "(i*ny+j)*nz+k", where, "cv_id formula");
        std::array<std::vector<double>, 3> axes;
        std::array<std::size_t, 3> n{};
        std::size_t total = 1;
        for (std::size_t d = 0; d < 3; ++d) {
            axes[d] = j.at("axes").at(std::array{"x", "y", "z"}[d]).as<std::vector<double>>();
            require(axes[d].size() >= 2, where, "empty axis");
            for (std::size_t p = 0; p < axes[d].size(); ++p)
                require(std::isfinite(axes[d][p]) && (p == 0 || axes[d][p] > axes[d][p - 1]),
                        where,
                        "axis must increase and be finite");
            n[d] = axes[d].size() - 1;
            require(total <= std::numeric_limits<std::size_t>::max() / n[d],
                    where,
                    "dimension overflow");
            total *= n[d];
        }
        for (auto key : {"temperature_K", "material_ids", "cv_id"}) {
            const auto& a = j.at(key);
            require(a.is_array() && a.size() == n[0], where, "shape");
            for (const auto& b : a.array_range()) {
                require(b.is_array() && b.size() == n[1], where, "shape");
                for (const auto& c : b.array_range())
                    require(c.is_array() && c.size() == n[2], where, "shape");
            }
        }
        std::vector<double> temperatures(total);
        for (std::size_t i = 0; i < n[0]; ++i)
            for (std::size_t k = 0; k < n[1]; ++k)
                for (std::size_t l = 0; l < n[2]; ++l) {
                    auto id = (i * n[1] + k) * n[2] + l;
                    where = r.thermal_json.string() + " cv_id=" + std::to_string(id);
                    require(index(j.at("cv_id")[i][k][l], where) == id,
                            where,
                            "cv_id formula/duplicate");
                    index(j.at("material_ids")[i][k][l], where);
                    double t = j.at("temperature_K")[i][k][l].as<double>();
                    require(
                        std::isfinite(t) && t > 0, where, "temperature must be finite and >0 K");
                    temperatures[id] = t;
                }
        std::istringstream lines(csv);
        std::string line;
        std::size_t row = 1;
        where = r.temperature_csv.string() + " line 1";
        require(bool(std::getline(lines, line)) &&
                    line ==
                        "# axes=x,y,z; order=C; cv_id=(i*ny+j)*nz+k; coordinates=m; temperature=K",
                where,
                "metadata/units/axis order");
        require(bool(std::getline(lines, line)) && line == "cv_id,i,j,k,x_m,y_m,z_m,temperature_K",
                r.temperature_csv.string() + " line 2",
                "header");
        ++row;
        std::vector<bool> seen(total, false);
        while (std::getline(lines, line)) {
            ++row;
            where = r.temperature_csv.string() + " line " + std::to_string(row);
            if (!line.empty() && line[0] == '#')
                continue;
            std::istringstream fields(line);
            std::vector<std::string> f;
            std::string token;
            while (std::getline(fields, token, ','))
                f.push_back(token);
            require(
                f.size() == 8 && !line.empty() && line.back() != ',', where, "expected 8 fields");
            auto id = index(J(number(f[0])), where);
            where += " cv_id=" + std::to_string(id);
            require(id < total && !seen[id], where, "invalid/duplicate cv_id");
            std::array<std::size_t, 3> ijk{};
            for (std::size_t d = 0; d < 3; ++d) {
                ijk[d] = index(J(number(f[d + 1])), where);
                require(ijk[d] < n[d], where, "index out of range");
                double x = number(f[d + 4]);
                require(std::isfinite(x) &&
                            std::abs(x - std::midpoint(axes[d][ijk[d]], axes[d][ijk[d] + 1])) <=
                                1e-12,
                        where,
                        "coordinate mismatch");
            }
            require((ijk[0] * n[1] + ijk[1]) * n[2] + ijk[2] == id, where, "cv_id formula");
            double t = number(f[7]);
            require(std::isfinite(t) && t > 0 && t == temperatures[id],
                    where,
                    "temperature mismatch/nonfinite");
            seen[id] = true;
        }
        for (std::size_t id = 0; id < total; ++id)
            require(seen[id],
                    r.temperature_csv.string() + " cv_id=" + std::to_string(id),
                    "missing cv_id");
        where = r.target_mesh.string();
        require(std::isfinite(r.containment_tolerance_m) && r.containment_tolerance_m >= 0,
                where,
                "invalid tolerance");
        require(!r.bindings.empty(), where, "missing binding table");
        require(!r.points.empty(), where, "empty target points");
        std::map<std::size_t, TargetPoint> points;
        std::map<std::size_t, double> sums;
        for (const auto& p : r.points) {
            require(points.emplace(p.target_id, p).second,
                    where,
                    "duplicate target_id=" + std::to_string(p.target_id));
            for (double x : p.coordinates_m)
                require(std::isfinite(x), where, "nonfinite target coordinate");
        }
        Result out;
        out.thermal_sha256 = r.thermal_sha256;
        out.temperature_sha256 = r.temperature_sha256;
        out.target_sha256 = r.target_sha256;
        out.source_count = total;
        std::set<std::pair<std::size_t, std::size_t>> pairs;
        for (const auto& b : r.bindings) {
            where = r.target_mesh.string() + " target_id=" + std::to_string(b.target_id) +
                    " source cv_id=" + std::to_string(b.source_cv_id);
            require(points.contains(b.target_id) && b.source_cv_id < total,
                    where,
                    "unknown binding id");
            require(pairs.emplace(b.target_id, b.source_cv_id).second, where, "duplicate binding");
            require(std::isfinite(b.weight) && b.weight >= 0, where, "invalid weight");
            const auto& p = points.at(b.target_id);
            std::array<std::size_t, 3> ijk{b.source_cv_id / (n[1] * n[2]),
                                           (b.source_cv_id / n[2]) % n[1],
                                           b.source_cv_id % n[2]};
            for (std::size_t d = 0; d < 3; ++d)
                require(p.coordinates_m[d] >= axes[d][ijk[d]] - r.containment_tolerance_m &&
                            p.coordinates_m[d] <= axes[d][ijk[d] + 1] + r.containment_tolerance_m,
                        where,
                        "point outside source cell");
            sums[b.target_id] += b.weight;
            out.samples.push_back(
                {b.target_id, p.cell_id, b.source_cv_id, b.weight, temperatures[b.source_cv_id]});
        }
        for (const auto& [id, p] : points) {
            (void)p;
            require(sums.contains(id),
                    r.target_mesh.string() + " target_id=" + std::to_string(id),
                    "uncovered point");
            require(std::abs(sums.at(id) - 1) <= 1e-12,
                    r.target_mesh.string() + " target_id=" + std::to_string(id),
                    "weight sum != 1");
        }
        out.covered_points = points.size();
        std::sort(out.samples.begin(), out.samples.end(), [](const Sample& a, const Sample& b) {
            return std::pair{a.target_id, a.source_cv_id} < std::pair{b.target_id, b.source_cv_id};
        });
        return out;
    } catch (const std::exception& e) {
        throw std::runtime_error(where + ": " + e.what());
    }
}
} // namespace chipcae::coupling::external_field
