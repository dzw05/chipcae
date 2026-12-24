#include "chipcae/coupling/external_field.hpp"
#include "chipcae/jobmgr/local_paths.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <jsoncons/json.hpp>
#include <locale>
#include <numeric>
#include <sstream>

namespace ef = chipcae::coupling::external_field;
using J = jsoncons::json;
namespace fs = std::filesystem;
void check(bool ok, const std::string& why) {
    if (!ok)
        throw std::runtime_error(why);
}
std::string bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    check(bool(in), "cannot open " + p.string());
    std::string s{std::istreambuf_iterator<char>(in), {}};
    check(!in.bad(), "read failed " + p.string());
    return s;
}
void put(const fs::path& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary);
    out << s;
    out.close();
    check(bool(out), "write failed " + p.string());
}
int main(int argc, char** argv) {
    fs::path staging;
    try {
        check(argc == 6 || (argc == 7 && std::string(argv[6]) == "--drop-binding"),
              "usage: rb1_external_field_e2e thermal.json temperature.csv thermal_sha csv_sha "
              "NEW_OUTPUT_DIR [--drop-binding]");
        ef::Request r;
        r.thermal_json = argv[1];
        r.temperature_csv = argv[2];
        r.thermal_sha256 = argv[3];
        r.temperature_sha256 = argv[4];
        auto source = bytes(r.thermal_json);
        check(chipcae::jobmgr::sha256_hex(source) == r.thermal_sha256, "thermal SHA-256 mismatch");
        check(chipcae::jobmgr::sha256_hex(bytes(r.temperature_csv)) == r.temperature_sha256,
              "temperature SHA-256 mismatch");
        auto j = J::parse(source);
        std::array<std::vector<double>, 3> axes;
        std::array<std::size_t, 3> n{};
        for (std::size_t d = 0; d < 3; ++d) {
            axes[d] = j.at("axes").at(std::array{"x", "y", "z"}[d]).as<std::vector<double>>();
            check(axes[d].size() >= 2, "missing boundary axes; no center reconstruction allowed");
            n[d] = axes[d].size() - 1;
            for (std::size_t a = 0; a < axes[d].size(); ++a)
                check(std::isfinite(axes[d][a]) && (a == 0 || axes[d][a] > axes[d][a - 1]),
                      "invalid boundary axes");
        }
        // Boundary status is established by array dimensions and reader's CSV midpoint checks.
        for (auto key : {"cv_id", "temperature_K", "material_ids"}) {
            const auto& a = j.at(key);
            check(a.size() == n[0], "axes are not boundary coordinates: x shape");
            for (const auto& b : a.array_range()) {
                check(b.size() == n[1], "axes are not boundary coordinates: y shape");
                for (const auto& c : b.array_range())
                    check(c.size() == n[2], "axes are not boundary coordinates: z shape");
            }
        }
        std::ostringstream mesh, binding;
        mesh.imbue(std::locale::classic());
        binding.imbue(std::locale::classic());
        mesh << std::scientific << std::setprecision(17) << "RB1_HEX8_V1 m\n";
        const auto node = [&](std::size_t i, std::size_t k, std::size_t l) {
            return (i * (n[1] + 1) + k) * (n[2] + 1) + l;
        };
        mesh << "NODES " << (n[0] + 1) * (n[1] + 1) * (n[2] + 1) << '\n';
        for (std::size_t i = 0; i <= n[0]; ++i)
            for (std::size_t k = 0; k <= n[1]; ++k)
                for (std::size_t l = 0; l <= n[2]; ++l)
                    mesh << node(i, k, l) << ',' << axes[0][i] << ',' << axes[1][k] << ','
                         << axes[2][l] << '\n';
        mesh << "HEX8 " << n[0] * n[1] * n[2] << '\n';
        binding << "target_id,source_cv_id,weight\n";
        for (std::size_t i = 0; i < n[0]; ++i)
            for (std::size_t k = 0; k < n[1]; ++k)
                for (std::size_t l = 0; l < n[2]; ++l) {
                    const auto e = (i * n[1] + k) * n[2] + l;
                    mesh << e << ',' << j.at("material_ids")[i][k][l].as<std::size_t>();
                    for (const auto& offset :
                         std::array<std::array<std::size_t, 3>, 8>{{{0, 0, 0},
                                                                    {1, 0, 0},
                                                                    {1, 1, 0},
                                                                    {0, 1, 0},
                                                                    {0, 0, 1},
                                                                    {1, 0, 1},
                                                                    {1, 1, 1},
                                                                    {0, 1, 1}}})
                        mesh << ',' << node(i + offset[0], k + offset[1], l + offset[2]);
                    mesh << '\n';
                    for (std::size_t q = 0; q < 8; ++q) {
                        std::array<double, 3> xyz{};
                        const std::array<std::size_t, 3> ijk{i, k, l};
                        for (std::size_t d = 0; d < 3; ++d) {
                            double lo = axes[d][ijk[d]], hi = axes[d][ijk[d] + 1];
                            double sign = ((q >> (2 - d)) & 1U) ? 1.0 : -1.0;
                            xyz[d] =
                                std::midpoint(lo, hi) + sign * ((hi - lo) / 2) / std::sqrt(3.0);
                        }
                        r.points.push_back({e * 8 + q, e, xyz});
                        if (!(argc == 7 && e == 0 && q == 0)) {
                            r.bindings.push_back({e * 8 + q, e, 1.0});
                            binding << e * 8 + q << ',' << e << ",1.00000000000000000\n";
                        }
                    }
                }
        const fs::path output = argv[5];
        check(!fs::exists(output), "output already exists");
        const fs::path candidate = output.string() + ".staging";
        check(fs::create_directory(candidate), "staging already exists");
        staging = candidate;
        put(staging / "mesh.hex8", mesh.str());
        r.target_mesh = staging / "mesh.hex8";
        r.target_sha256 = chipcae::jobmgr::sha256_hex(mesh.str());
        auto result = ef::read(r);
        put(staging / "bindings.csv", binding.str());
        std::ostringstream samples;
        samples.imbue(std::locale::classic());
        samples << std::setprecision(17) << "target_id,source_cv_id,T_K\n";
        double minimum = INFINITY, maximum = -INFINITY;
        J hotspot = J::null();
        for (const auto& s : result.samples) {
            minimum = std::min(minimum, s.T_K);
            maximum = std::max(maximum, s.T_K);
            if (s.source_cv_id == 27277)
                hotspot = s.T_K;
            samples << s.target_id << ',' << s.source_cv_id << ',' << s.T_K << '\n';
        }
        put(staging / "samples.csv", samples.str());
        J summary;
        summary["thermal_sha256"] = result.thermal_sha256;
        summary["temperature_sha256"] = result.temperature_sha256;
        summary["target_sha256"] = result.target_sha256;
        summary["binding_sha256"] = chipcae::jobmgr::sha256_hex(binding.str());
        summary["target_points"] = r.points.size();
        summary["covered_points"] = result.covered_points;
        summary["missing_points"] = result.missing_points;
        summary["duplicate_ids"] = result.duplicate_ids;
        summary["min_T_K"] = minimum;
        summary["max_T_K"] = maximum;
        summary["cv_27277_T_K"] = hotspot;
        put(staging / "summary.json", summary.to_string() + "\n");
        if (const char* results = std::getenv("BF1_RESULTS"))
            put(fs::path(results) / (output.filename().string() + "-summary.json"),
                summary.to_string() + "\n");
        fs::rename(staging, output);
        staging.clear();
        std::cout << summary << '\n';
        return 0;
    } catch (const std::exception& e) {
        if (!staging.empty()) {
            std::error_code ec;
            fs::remove_all(staging, ec);
        }
        std::cerr << e.what() << '\n';
        return 1;
    }
}
