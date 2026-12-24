#include "chipcae/coupling/external_field.hpp"
#include "chipcae/jobmgr/local_paths.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <jsoncons/json.hpp>
#include <sstream>
#include <stdexcept>
using namespace chipcae::coupling::external_field;
using J = jsoncons::json;
int main() {
    // Synthetic 3 x 2 x 2 grid only; no RB1 data.
    auto dir = std::filesystem::temp_directory_path() /
               ("synthetic-external-field-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(dir);
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() { std::filesystem::remove_all(p); }
    } cleanup{dir};
    J j = J::parse(
        R"({"axis_order":["x","y","z"],"coordinate_unit":"m","cv_id_formula":"(i*ny+j)*nz+k","axes":{"x":[0,1,2,3],"y":[0,1,2],"z":[0,1,2]}})");
    std::vector<std::string> rows;
    for (auto key : {"cv_id", "temperature_K", "material_ids"}) {
        J a = J::array();
        for (int i = 0; i < 3; ++i) {
            J b = J::array();
            for (int k = 0; k < 2; ++k) {
                J c = J::array();
                for (int l = 0; l < 2; ++l) {
                    int id = (i * 2 + k) * 2 + l;
                    c.push_back(std::string(key) == "cv_id"           ? id
                                : std::string(key) == "temperature_K" ? 300 + id
                                                                      : 0);
                }
                b.push_back(c);
            }
            a.push_back(b);
        }
        j[key] = a;
    }
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 2; ++k)
            for (int l = 0; l < 2; ++l) {
                int id = (i * 2 + k) * 2 + l;
                std::ostringstream s;
                s << id << ',' << i << ',' << k << ',' << l << ',' << i + 0.5 << ',' << k + 0.5
                  << ',' << l + 0.5 << ',' << 300 + id;
                rows.push_back(s.str());
            }
    const std::string metadata =
        "# axes=x,y,z; order=C; cv_id=(i*ny+j)*nz+k; coordinates=m; temperature=K\n";
    const std::string header = "cv_id,i,j,k,x_m,y_m,z_m,temperature_K\n";
    auto csv = [&](const std::vector<std::string>& rr) {
        std::string s = metadata + header;
        for (const auto& row : rr)
            s += row + '\n';
        return s + "# outward_side_W=0\n";
    };
    Request base;
    base.thermal_json = dir / "thermal.json";
    base.temperature_csv = dir / "temperature.csv";
    base.target_mesh = dir / "mesh.synthetic";
    base.points = {{10, 7, {0.5, 0.5, 0.5}}, {20, 8, {2.5, 1.5, 1.5}}};
    base.bindings = {{10, 0, 1}, {20, 11, 1}};
    auto put = [](const std::filesystem::path& p, const std::string& s) {
        std::ofstream(p, std::ios::binary) << s;
        return chipcae::jobmgr::sha256_hex(s);
    };
    auto setup = [&](J doc, std::string text) {
        auto r = base;
        r.thermal_sha256 = put(r.thermal_json, doc.to_string());
        r.temperature_sha256 = put(r.temperature_csv, text);
        r.target_sha256 = put(r.target_mesh, "synthetic mesh bytes");
        return r;
    };
    int checks = 0;
    auto reject = [&](const Request& r, const std::string& expected) {
        try {
            read(r);
        } catch (const std::runtime_error& e) {
            if (std::string(e.what()).find(expected) == std::string::npos)
                throw;
            ++checks;
            return;
        }
        throw std::runtime_error("accepted invalid input: " + expected);
    };
    try {
        auto r = setup(j, csv(rows));
        auto a = read(r);
        if (a.samples.size() != 2 || std::abs(a.samples[1].T_K - 311) > 1e-12 ||
            a.covered_points != 2 || a.missing_points || a.duplicate_ids ||
            a.temperature_unit != "K" || a.target_sha256 != r.target_sha256)
            throw std::runtime_error("positive result");
        ++checks;
        auto reversed = rows;
        std::reverse(reversed.begin(), reversed.end());
        r = setup(j, csv(reversed));
        auto b = read(r);
        if (std::abs(a.samples[0].T_K - b.samples[0].T_K) > 1e-12 ||
            a.samples[1].source_cv_id != b.samples[1].source_cv_id)
            throw std::runtime_error("reorder");
        ++checks;
        r = setup(j, csv(rows));
        r.thermal_sha256 = "bad";
        reject(r, "SHA-256");
        r = setup(j, csv(rows));
        r.temperature_sha256 = "bad";
        reject(r, "SHA-256");
        auto rr = rows;
        rr.pop_back();
        reject(setup(j, csv(rr)), "missing cv_id");
        rr = rows;
        rr.push_back(rows[0]);
        reject(setup(j, csv(rr)), "duplicate cv_id");
        auto doc = j;
        doc["axis_order"] = J::parse(R"(["z","y","x"])");
        reject(setup(doc, csv(rows)), "axis order");
        doc = j;
        doc["coordinate_unit"] = "mm";
        reject(setup(doc, csv(rows)), "unit");
        doc = j;
        doc["temperature_unit"] = "C";
        reject(setup(doc, csv(rows)), "unit");
        auto text = csv(rows);
        text.replace(text.find("axes=x,y,z"), 10, "axes=z,y,x");
        reject(setup(j, text), "metadata");
        text = csv(rows);
        text.replace(text.find("temperature=K"), 13, "temperature=C");
        reject(setup(j, text), "metadata");
        rr = rows;
        rr[0] = "0,0,0,0,0.5,0.5,0.5,nan";
        reject(setup(j, csv(rr)), "nonfinite");
        doc = j;
        doc["temperature_K"][0][0][0] = 0;
        reject(setup(doc, csv(rows)), ">0 K");
        r = setup(j, csv(rows));
        r.target_sha256 = "bad";
        reject(r, "SHA-256");
        r = setup(j, csv(rows));
        r.bindings.pop_back();
        reject(r, "uncovered");
        r = setup(j, csv(rows));
        r.bindings[0].weight = 0.9;
        reject(r, "weight sum");
        r = setup(j, csv(rows));
        r.bindings.clear();
        reject(r, "missing binding");
        r = setup(j, csv(rows));
        r.points[0].coordinates_m[0] = 1.1;
        reject(r, "outside");
        r = setup(j, csv(rows));
        r.bindings[0].source_cv_id = 12;
        reject(r, "unknown binding");
        rr = rows;
        rr[0] = "0,0,0,0,0.6,0.5,0.5,300";
        reject(setup(j, csv(rr)), "coordinate mismatch");
        rr = rows;
        rr[0] = "0,0,0,0,0.5,0.5,0.5,301";
        reject(setup(j, csv(rr)), "temperature mismatch");
        doc = j;
        doc["cv_id"][0][0][0] = 1;
        reject(setup(doc, csv(rows)), "cv_id formula");
        doc = j;
        doc["material_ids"] = J::array();
        reject(setup(doc, csv(rows)), "shape");
        std::cout << "synthetic external field: " << checks << " checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
