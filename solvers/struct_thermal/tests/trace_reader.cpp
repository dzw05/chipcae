#include "chipcae/coupling/trace_reader.hpp"

#include "chipcae/solvers/struct_thermal/thermal.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <bit>
#include <chrono>
#include <fstream>
#include <iostream>
#include <jsoncons/json.hpp>
#include <stdexcept>
using Json = jsoncons::ojson;
namespace fs = std::filesystem;
using namespace chipcae::solvers::struct_thermal;
void check(bool ok, const char* reason) {
    if (!ok)
        throw std::runtime_error(reason);
}
struct Fixture {
    fs::path root = fs::temp_directory_path() /
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    Json meta;
    Fixture() { fs::create_directories(root / "arrays"); }
    ~Fixture() { fs::remove_all(root); }
    template <class T>
    void put(const char* name, std::vector<T> values, const char* dtype, Json shape) {
        const auto path = std::string("arrays/") + name + ".bin";
        std::ofstream out(root / path, std::ios::binary);
        for (auto value : values) {
            auto* p = reinterpret_cast<char*>(&value);
            if constexpr (std::endian::native != std::endian::little)
                std::reverse(p, p + sizeof(T));
            out.write(p, sizeof(T));
        }
        auto& ref = meta["arrays"][name];
        ref["path"] = path;
        ref["shape"] = shape;
        ref["dtype"] = dtype;
        ref["order"] = "C";
        ref["length"] = values.size() * sizeof(T);
    }
    void save() {
        std::ofstream out(root / "evidence.json");
        out << meta;
    }
};
template <class T>
std::vector<T> inverse(const std::vector<T>& v) {
    auto r = v;
    for (std::size_t i = 0; i < 7; ++i)
        for (std::size_t j = 0; j < 4; ++j)
            for (std::size_t k = 0; k < 3; ++k)
                r[(i * 4 + j) * 3 + k] = v[(j * 7 + i) * 3 + k];
    return r;
}
int main() try {
    Kokkos::ScopeGuard guard;
    Fixture f;
    f.meta["schema"] = "chipcae.screen-trace-evidence/1";
    f.meta["layers"] = Json::parse("[{}]");
    auto shape = Json::parse("[4,7,3]");
    std::vector<std::uint32_t> material(84);
    std::vector<double> fraction(84);
    std::vector<std::uint8_t> flags(84);
    for (std::size_t j = 0; j < 4; ++j)
        for (std::size_t i = 0; i < 7; ++i)
            for (std::size_t k = 0; k < 3; ++k) {
                auto b = (j * 7 + i) * 3 + k;
                material[b] = j == 0 ? 1U : 0U;
                fraction[b] = j == 0 ? .75 : 0.;
                flags[b] = static_cast<std::uint8_t>((i + 2 * j + k) % 2);
            }
    for (auto name : {"x_m", "y_m", "z_m"}) {
        std::size_t n = std::string(name) == "x_m" ? 7 : std::string(name) == "y_m" ? 4 : 3;
        std::vector<double> axis(n + 1);
        for (std::size_t i = 0; i <= n; ++i)
            axis[i] = static_cast<double>(i) * .001;
        auto s = Json::parse("[]");
        s.push_back(n + 1);
        f.put(name, axis, "<f8", s);
    }
    f.put("material", material, "<u4", shape);
    f.put("fraction", fraction, "<f8", shape);
    f.put("vertical_fraction", fraction, "<f8", shape);
    for (auto name : {"direction", "through", "unconfirmed"})
        f.put(name, flags, "|u1", shape);
    f.put("k_W_mK", std::vector<double>{2, 3, 4, 8, 12, 16}, "<f8", Json::parse("[2,3]"));
    f.put("layer_volume_m3", std::vector<double>{84e-9}, "<f8", Json::parse("[1]"));
    f.save();
    auto a = chipcae::coupling::read_trace_evidence(f.root / "evidence.json", {7, 4, 3});
    auto correct = [&](const auto& ids) {
        for (std::size_t i = 0; i < 7; ++i)
            for (std::size_t j = 0; j < 4; ++j)
                for (std::size_t k = 0; k < 3; ++k)
                    if (ids[(i * 4 + j) * 3 + k] != (j == 0 ? 1U : 0U))
                        return false;
        return true;
    };
    check(correct(a.material), "native copper coordinates");
    auto omitted = a.material;
    for (std::size_t i = 0; i < 7; ++i)
        for (std::size_t j = 0; j < 4; ++j)
            for (std::size_t k = 0; k < 3; ++k)
                omitted[(j * 7 + i) * 3 + k] = a.material[(i * 4 + j) * 3 + k];
    check(!correct(omitted), "missing inverse must fail coordinate oracle");
    check(!correct(inverse(a.material)), "double inverse must fail coordinate oracle");
    for (std::size_t c = 0; c < 84; ++c) {
        check(std::abs(a.fraction[c] - inverse(fraction)[c]) < 1e-10, "fraction");
        check(std::abs(a.vertical_fraction[c] - inverse(fraction)[c]) < 1e-10, "vertical fraction");
        check(a.direction[c] == inverse(flags)[c] && a.through[c] == inverse(flags)[c] &&
                  a.unconfirmed[c] == inverse(flags)[c],
              "flags");
    }
    std::vector<Triple> tensors;
    for (std::size_t t = 0; t < a.conductivity.size(); t += 3)
        tensors.push_back({a.conductivity[t], a.conductivity[t + 1], a.conductivity[t + 2]});
    auto problem = mapped_problem(
        Tensor::diag3,
        a.x,
        a.y,
        a.z,
        tensors,
        a.material,
        a.direction,
        static_cast<std::size_t>(std::count(a.direction.begin(), a.direction.end(), 1)));
    check(bool(problem), "mapped_problem");
    auto p = problem.value();
    p.sources = {{{.006, 0, .002}, {.007, .001, .003}, 1}};
    auto solved = solve(p);
    check(bool(solved), "solve");
    auto& rise = solved.value().rise;
    check(std::max_element(rise.begin(), rise.end()) - rise.begin() == 74,
          "hotspot expected (6,0,2)");
    std::cout << "hotspot=(6,0,2); missing/double inverse detected; six native fields PASS\n";
    auto original = f.meta;
    auto reject = [&](const char* label, const char* context = nullptr) {
        f.save();
        bool rejected = false;
        try {
            (void)chipcae::coupling::read_trace_evidence(f.root / "evidence.json", {7, 4, 3});
        } catch (const std::runtime_error& e) {
            rejected = true;
            if (context)
                check(std::string(e.what()).find(context) != std::string::npos,
                      "field-contextual reader error required");
            std::cout << label << ": " << e.what() << '\n';
        }
        check(rejected, label);
        f.meta = original;
    };
    // Preserve the valid prefix so read() reaches count() for the fractional dimension.
    f.meta["arrays"]["material"]["shape"] = original["arrays"]["material"]["shape"];
    f.meta["arrays"]["material"]["shape"][1] = 7.5;
    reject("material noninteger shape", "trace evidence/material: nonnegative integer required");
    f.meta["arrays"]["material"]["length"] = 336.5;
    reject("material noninteger length", "trace evidence/material");
    f.meta["arrays"]["k_W_mK"]["shape"] = Json::parse("[2.5,3]");
    reject("k_W_mK noninteger materials", "trace evidence/k_W_mK");
    f.meta["arrays"]["material"]["shape"] = Json::parse("[7,4,3]");
    reject("shape");
    f.meta["arrays"]["material"]["dtype"] = "<f8";
    reject("dtype");
    f.meta["arrays"]["fraction"]["order"] = "F";
    reject("order");
    f.meta["arrays"]["material"]["length"] = 1;
    reject("length");
    fs::resize_file(f.root / "arrays/material.bin", 335);
    reject("truncation");
    fs::resize_file(f.root / "arrays/material.bin", 337);
    reject("trailing bytes", "trace evidence/material: file size mismatch");
    fs::remove(f.root / "arrays/material.bin");
    reject("missing file", "trace evidence/material: file size mismatch");
    fs::create_directory(f.root / "arrays/material.bin");
    reject("nonregular file", "trace evidence/material: file size mismatch");
    f.put("k_W_mK", std::vector<double>{}, "<f8", Json::parse("[0,3]"));
    reject("empty materials", "trace evidence/k_W_mK: empty tensor table");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
