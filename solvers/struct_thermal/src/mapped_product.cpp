#include "chipcae/io/file_sha256.hpp"
#include "chipcae/solvers/struct_thermal/mapped_file.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <jsoncons/json.hpp>
#include <jsoncons/json_cursor.hpp>
#include <set>
#include <sstream>

namespace {
using namespace chipcae::solvers::struct_thermal;
using J = jsoncons::json;
void require(bool ok, const char* why) {
    if (!ok)
        throw std::invalid_argument(why);
}
void keys(const J& j, std::initializer_list<std::string_view> names) {
    require(j.is_object() && j.size() == names.size(), "unknown or missing condition field");
    for (auto name : names)
        require(j.contains(name), "missing condition field");
}
Triple triple(const J& j) {
    require(j.is_array() && j.size() == 3, "expected xyz triple");
    Triple t{};
    for (std::size_t d = 0; d < 3; ++d) {
        require(j[d].is_number(), "expected numeric coordinate");
        t[d] = j[d].as<double>();
        require(std::isfinite(t[d]), "nonfinite coordinate");
    }
    return t;
}
J conditions(const char* path, Problem& p) {
    require(std::filesystem::is_regular_file(path) &&
                std::filesystem::file_size(path) <= 1024 * 1024,
            "invalid conditions file");
    std::ifstream in(path);
    require(bool(in), "cannot open conditions");
    const std::string bytes{std::istreambuf_iterator<char>(in), {}};
    require(!in.bad() && bytes.size() <= 1024 * 1024, "conditions read failed");
    // A DOM alone would silently choose one of two conflicting declarations.
    jsoncons::json_string_cursor cursor(bytes);
    std::vector<std::set<std::string>> objects;
    for (; !cursor.done(); cursor.next()) {
        using E = jsoncons::staj_event_type;
        const auto& event = cursor.current();
        if (event.event_type() == E::begin_object)
            objects.emplace_back();
        else if (event.event_type() == E::end_object) {
            require(!objects.empty(), "invalid conditions object");
            objects.pop_back();
        } else if (event.event_type() == E::key)
            require(!objects.empty() && objects.back().insert(event.get<std::string>()).second,
                    "duplicate condition key");
    }
    auto j = J::parse(bytes);
    keys(j, {"schema", "profile", "boundaries", "surface_sources"});
    require(j.at("schema").as<std::string>() == "chipcae.thermal-conditions/1",
            "unsupported conditions version");
    // The PCB projection does not establish silicon/TIM/lid geometry or STEP contacts.
    // Keep the first-run profile closed until that production assembly is supplied.
    require(
        j.at("profile").as<std::string>() == "synthetic",
        "UNSUPPORTED real RB1 profile: assembled silicon/TIM/lid geometry and contacts required");
    const auto& boundaries = j.at("boundaries");
    require(boundaries.is_array() && boundaries.size() == 6, "declare all six boundaries");
    p.boundaries.clear();
    for (const auto& b : boundaries.array_range()) {
        auto kind = b.at("kind").as<std::string>();
        if (kind == "adiabatic") {
            keys(b, {"kind"});
            p.boundaries.push_back({BoundaryKind::adiabatic, 0, 0});
        } else if (kind == "convective") {
            keys(b, {"kind", "ambient_K", "h_W_m2K"});
            require(b.at("ambient_K").is_number() && b.at("h_W_m2K").is_number(),
                    "boundary values must be numbers");
            p.boundaries.push_back({BoundaryKind::convective,
                                    b.at("ambient_K").as<double>(),
                                    b.at("h_W_m2K").as<double>()});
        } else
            throw std::invalid_argument("unsupported explicit boundary");
    }
    const auto& sources = j.at("surface_sources");
    require(sources.is_array() && !sources.empty() && sources.size() <= 4096,
            "explicit nonempty source inventory required");
    std::set<std::string> ids;
    for (const auto& s : sources.array_range()) {
        keys(s, {"id", "lo_m", "hi_m", "watts"});
        auto id = s.at("id").as<std::string>();
        require(!id.empty() && ids.insert(id).second, "empty or duplicate source id");
        require(s.at("watts").is_number(), "source watts must be numeric");
        p.surface_sources.push_back(
            {triple(s.at("lo_m")), triple(s.at("hi_m")), s.at("watts").as<double>()});
    }
    return j;
}
} // namespace
int main(int argc, char** argv) try {
    require(argc == 4,
            "usage: struct_thermal_mapped mapped_problem.txt conditions.json OUTPUT_DIR");
    const auto before = chipcae::io::file_sha256(argv[1]);
    require(bool(before), "cannot hash mapping input");
    auto mapped = read_mapped_file(argv[1]);
    if (!mapped)
        throw std::invalid_argument(mapped.error().path + ": " + mapped.error().reason);
    auto p = std::move(mapped.value());
    const auto after = chipcae::io::file_sha256(argv[1]);
    require(after && before->hex == after->hex && before->bytes == after->bytes,
            "mapping input changed while parsing");
    auto declared = conditions(argv[2], p);
    std::size_t flags = 0;
    for (auto f : p.direction)
        flags += f;
    std::cerr << "mapped_problem opened and parsed cells=" << p.material.size()
              << " direction_count=" << flags << '\n';
    if (flags)
        std::cerr << "方向性未表达、需局部精算或升级\n";
    const std::filesystem::path out(argv[3]);
    require(!std::filesystem::exists(out), "output already exists");
    Kokkos::ScopeGuard runtime;
    auto result = solve(p);
    if (!result)
        throw std::runtime_error(result.error().path + ": " + result.error().reason);
    const auto& r = result.value();
    require(r.true_relative_residual <= 1e-12, "original equation residual exceeds 1e-12");
    const double scale = std::max(1.0, std::abs(r.balance.input_W));
    require(std::abs(r.balance.injected_W - r.balance.input_W) <= 1e-12 * scale &&
                std::abs(r.balance.external_W - r.balance.input_W) <= 1e-12 * scale,
            "power balance failed");
    std::ostringstream audit;
    write_audit_json(audit, p, r);
    require(bool(audit), "cannot serialize thermal audit");
    auto receipt = J::parse(audit.str());
    receipt["validation_profile"] = "synthetic_explicit_surface_source";
    receipt["conditions"] = declared;
    receipt["input_W"] = r.balance.input_W;
    receipt["external_W"] = r.balance.external_W;
    receipt["mapping_file"] = std::filesystem::path(argv[1]).filename().string();
    receipt["mapping_sha256"] = after->hex;
    // Re-open the written field in the consumer tests; never infer readback from solve success.
    std::filesystem::create_directory(out);
    std::ofstream field(out / "temperature.csv"), report(out / "thermal.json");
    field.exceptions(std::ios::badbit | std::ios::failbit);
    report.exceptions(std::ios::badbit | std::ios::failbit);
    write_field(field, p, r);
    report << pretty_print(receipt) << '\n';
    field.close();
    report.close();
    std::cout << std::setprecision(17) << "input_W=" << r.balance.input_W
              << " injected_W=" << r.balance.injected_W << " external_W=" << r.balance.external_W
              << " residual=" << r.true_relative_residual
              << " peak_K=" << receipt.at("receipt").at("temperature_K").as<double>()
              << " xyz_m=" << receipt.at("receipt").at("xyz_m") << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}
