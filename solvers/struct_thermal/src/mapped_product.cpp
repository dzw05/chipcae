#include "chipcae/io/file_sha256.hpp"
#include "chipcae/solvers/struct_thermal/mapped_file.hpp"
#include "rb1_case.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <jsoncons/json.hpp>
#include <jsoncons/json_cursor.hpp>
#include <limits>
#include <numeric>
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
bool near(double a, double b) {
    return std::abs(a - b) <= 1e-14 + 1e-10 * std::max(std::abs(a), std::abs(b));
}
std::filesystem::path relative_file(const std::filesystem::path& owner, const J& ref) {
    keys(ref, {"path", "sha256"});
    require(ref.at("path").is_string() && ref.at("sha256").is_string(),
            "invalid evidence reference types");
    auto path = std::filesystem::path(ref.at("path").as<std::string>());
    require(!path.empty(), "empty evidence path");
    return path.is_absolute() ? path : owner.parent_path() / path;
}
std::filesystem::path verified_file(const std::filesystem::path& owner, const J& ref) {
    auto path = relative_file(owner, ref);
    const auto hash = chipcae::io::file_sha256(path);
    require(hash && hash->hex == ref.at("sha256").as<std::string>(), "evidence SHA mismatch");
    return path;
}
J read_json(const std::filesystem::path& path, std::size_t limit = 1024 * 1024) {
    require(std::filesystem::is_regular_file(path) && std::filesystem::file_size(path) <= limit,
            "invalid JSON evidence file");
    std::ifstream in(path);
    require(bool(in), "cannot open JSON evidence");
    const std::string bytes{std::istreambuf_iterator<char>(in), {}};
    require(!in.bad() && bytes.size() <= limit, "JSON evidence read failed");
    jsoncons::json_string_cursor cursor(bytes);
    std::vector<std::set<std::string>> objects;
    for (; !cursor.done(); cursor.next()) {
        using E = jsoncons::staj_event_type;
        const auto& event = cursor.current();
        if (event.event_type() == E::begin_object)
            objects.emplace_back();
        else if (event.event_type() == E::end_object) {
            require(!objects.empty(), "invalid JSON object");
            objects.pop_back();
        } else if (event.event_type() == E::key)
            require(!objects.empty() && objects.back().insert(event.get<std::string>()).second,
                    "duplicate condition key");
    }
    return J::parse(bytes);
}
double number(const J& j) {
    require(j.is_number(), "expected number");
    const double v = j.as<double>();
    require(std::isfinite(v), "nonfinite evidence number");
    return v;
}
struct Body {
    std::string id, role;
    Triple lo, hi;
    std::uint32_t material;
};
bool contains(const Triple& lo, const Triple& hi, const Triple& q) {
    for (std::size_t d = 0; d < 3; ++d)
        if (q[d] < lo[d] || q[d] >= hi[d])
            return false;
    return true;
}
void native_provenance(const J& native, const J& a, std::string_view mapped_sha) {
    require(native.at("schema").as<std::string>() == "chipcae.screen-trace-evidence/1" &&
                native.at("source").at("kind").as<std::string>() == "board" &&
                native.at("mapped_problem").at("sha256").as<std::string>() == mapped_sha &&
                native.at("material_map").at("sha256") == a.at("source_materials").at("sha256") &&
                native.at("mapper").at("raw_sha256") == a.at("source_board").at("sha256"),
            "formal native import provenance mismatch");
    const auto& originals = native.at("originals");
    require(originals.is_array() && originals.size() == 1 &&
                originals[0].at("sha256") == a.at("source_board").at("sha256"),
            "formal native original identity mismatch");
}
void assemble_geometry(const J&, Problem&);
// Evidence is verified before constructing a new grid; the PCB input is never mutated on failure.
J real_assembly(const J& ref,
                const std::filesystem::path& condition_path,
                std::string_view mapped_sha,
                Problem& p) {
    const auto file = verified_file(condition_path, ref);
    const auto a = read_json(file);
    verified_file(condition_path, ref); // detects replacement during parse
    keys(a,
         {"schema",
          "units",
          "mapped_sha256",
          "source_step",
          "source_board",
          "source_materials",
          "native_evidence",
          "placement_m",
          "bodies",
          "contacts",
          "lower_path"});
    require(a.at("schema").as<std::string>() == "chipcae.rb1-assembly/1" &&
                a.at("units").as<std::string>() == "m",
            "unsupported assembly schema/units");
    require(a.at("mapped_sha256").as<std::string>() == mapped_sha,
            "assembly bound to different mapped_problem");
    verified_file(file, a.at("source_step"));
    verified_file(file, a.at("source_board"));
    verified_file(file, a.at("source_materials"));
    require(a.at("source_board").at("sha256").as<std::string>() ==
                    "b133bc36c6b008b078b86be7293394e2e3bc0601663e942b5716a3bab4c678f3" &&
                a.at("source_materials").at("sha256").as<std::string>() ==
                    "1b3e7941cfe6a801162182615468cf94896d419b25a265f67f735c637595eea5",
            "RB1 original board/material identity mismatch");
    const auto native_file = verified_file(file, a.at("native_evidence"));
    const auto native = read_json(native_file, 64 * 1024 * 1024);
    verified_file(file, a.at("native_evidence"));
    native_provenance(native, a, mapped_sha);
    assemble_geometry(a, p);
    return a;
}
void assemble_geometry(const J& a, Problem& p) {
    const auto shift = triple(a.at("placement_m"));
    require(a.at("bodies").is_array() && !a.at("bodies").empty(), "missing STEP bodies");
    Problem q = p;
    std::vector<Body> bodies;
    std::set<std::string> ids, roles;
    for (const auto& b : a.at("bodies").array_range()) {
        keys(b, {"id", "role", "lo_m", "hi_m", "volume_m3", "k_W_mK"});
        require(b.at("id").is_string() && b.at("role").is_string(), "invalid body identity type");
        Body body{b.at("id").as<std::string>(),
                  b.at("role").as<std::string>(),
                  triple(b.at("lo_m")),
                  triple(b.at("hi_m")),
                  0};
        require(!body.id.empty() && ids.insert(body.id).second && roles.insert(body.role).second,
                "duplicate body id or role");
        require(rb1::is_role(body.role), "unknown body role");
        double volume = 1;
        for (std::size_t d = 0; d < 3; ++d) {
            require(body.hi[d] > body.lo[d], "invalid STEP box");
            volume *= body.hi[d] - body.lo[d];
            body.lo[d] += shift[d];
            body.hi[d] += shift[d];
            require(std::isfinite(body.lo[d]) && std::isfinite(body.hi[d]) &&
                        body.hi[d] > body.lo[d],
                    "invalid translated STEP box");
        }
        const auto measured = number(b.at("volume_m3"));
        require(measured > 0 && std::abs(volume - measured) <= 1e-9 * volume,
                "STEP solid is not proven cuboid");
        const auto k = number(b.at("k_W_mK"));
        require(k > 0, "invalid body conductivity");
        require(q.materials.size() < std::numeric_limits<std::uint32_t>::max(),
                "material overflow");
        body.material = static_cast<std::uint32_t>(q.materials.size());
        q.materials.push_back({Tensor::diag3, {k, k, k}});
        bodies.push_back(body);
    }
    auto role = [&](std::string_view name) -> const Body& {
        for (const auto& b : bodies)
            if (b.role == name)
                return b;
        throw std::invalid_argument("missing required STEP role");
    };
    const auto& silicon = role("silicon");
    const auto& tim = role("tim");
    const auto& lid = role("lid");
    role("adhesive");
    auto by_id = [&](const std::string& id) -> const Body& {
        for (const auto& b : bodies)
            if (b.id == id)
                return b;
        throw std::invalid_argument("unknown contact body");
    };
    const Triple board_lo{p.x.front(), p.y.front(), p.z.front()};
    const Triple board_hi{p.x.back(), p.y.back(), p.z.back()};
    for (const auto& b : bodies) {
        require(b.lo[2] >= board_hi[2], "body overlaps PCB or below PCB top");
        for (const auto& c : bodies) {
            if (b.id >= c.id)
                continue;
            bool overlap = true;
            for (std::size_t d = 0; d < 3; ++d)
                overlap = overlap && std::min(b.hi[d], c.hi[d]) > std::max(b.lo[d], c.lo[d]);
            require(!overlap, "overlapping STEP bodies");
        }
    }
    const auto& lower = a.at("lower_path");
    keys(lower, {"kind", "material_ref", "k_W_mK", "gap_m"});
    require(lower.at("kind").as<std::string>() == "air_gap" &&
                lower.at("material_ref").as<std::string>() == rb1::lower_air_material_ref &&
                near(number(lower.at("k_W_mK")), rb1::air_k_W_mK),
            "unproven lower air material");
    const double gap = silicon.lo[2] - board_hi[2];
    require(gap > 0 && near(gap, number(lower.at("gap_m"))), "lower gap mismatch");
    for (std::size_t d = 0; d < 2; ++d)
        require(silicon.lo[d] >= board_lo[d] && silicon.hi[d] <= board_hi[d],
                "silicon lower path outside PCB");
    for (const auto& b : bodies) {
        if (b.id == silicon.id)
            continue;
        const bool xy = std::min(b.hi[0], silicon.hi[0]) > std::max(b.lo[0], silicon.lo[0]) &&
                        std::min(b.hi[1], silicon.hi[1]) > std::max(b.lo[1], silicon.lo[1]);
        require(!(xy && b.lo[2] < silicon.lo[2] && b.hi[2] > board_hi[2]),
                "obstructed lower air path");
    }
    require(a.at("contacts").is_array(), "missing contact evidence");
    std::set<std::pair<std::string, std::string>> pairs;
    for (const auto& c : a.at("contacts").array_range()) {
        keys(c, {"a", "b", "axis", "coordinate_m", "lo_m", "hi_m", "area_m2", "distance_m"});
        require(c.at("a").is_string() && c.at("b").is_string(), "invalid contact identity type");
        const auto& b = by_id(c.at("a").as<std::string>());
        const auto& d = by_id(c.at("b").as<std::string>());
        require(b.id != d.id && pairs.insert(std::minmax(b.id, d.id)).second,
                "duplicate/self contact");
        require(c.at("axis").is_uint64() && c.at("axis").as<std::uint64_t>() == 2,
                "unsupported contact axis");
        const auto lo = triple(c.at("lo_m")), hi = triple(c.at("hi_m"));
        const double z = number(c.at("coordinate_m"));
        // Shared topology requires identical planes; proximity is not contact.
        require(std::abs(number(c.at("distance_m"))) <= 0 &&
                    ((b.hi[2] == d.lo[2] && near(z, b.hi[2])) ||
                     (d.hi[2] == b.lo[2] && near(z, d.hi[2]))),
                "contact distance mismatch");
        double area = 1;
        for (std::size_t dim = 0; dim < 2; ++dim) {
            const double l = std::max(b.lo[dim], d.lo[dim]);
            const double h = std::min(b.hi[dim], d.hi[dim]);
            require(h > l && near(l, lo[dim]) && near(h, hi[dim]), "contact rectangle mismatch");
            area *= h - l;
        }
        require(near(lo[2], z) && near(hi[2], z) &&
                    std::abs(number(c.at("area_m2")) - area) <= 1e-9 * area,
                "contact area mismatch");
    }
    require(pairs.contains(std::minmax(silicon.id, tim.id)) &&
                pairs.contains(std::minmax(tim.id, lid.id)) && near(silicon.hi[2], tim.lo[2]) &&
                near(tim.hi[2], lid.lo[2]),
            "missing silicon-TIM-lid upward path");
    // Every shared solid interface becomes conductive in TPFA. It must have evidence,
    // including contacts beyond the required upward path; otherwise grid insertion
    // would silently invent an additional thermal connection.
    for (const auto& b : bodies)
        for (const auto& c : bodies) {
            if (b.id >= c.id)
                continue;
            for (std::size_t normal = 0; normal < 3; ++normal) {
                if (b.hi[normal] != c.lo[normal] && c.hi[normal] != b.lo[normal])
                    continue;
                bool face = true;
                for (std::size_t d = 0; d < 3; ++d)
                    if (d != normal)
                        face = face && std::min(b.hi[d], c.hi[d]) > std::max(b.lo[d], c.lo[d]);
                require(!face || pairs.contains(std::minmax(b.id, c.id)),
                        "shared STEP face lacks contact evidence");
            }
        }
    // Insert exact interfaces. No averaging, snapping, or cell-center overwrite of PCB data.
    std::array<Field*, 3> axes{&q.x, &q.y, &q.z};
    for (std::size_t d = 0; d < 3; ++d) {
        for (const auto& b : bodies) {
            axes[d]->push_back(b.lo[d]);
            axes[d]->push_back(b.hi[d]);
        }
        std::sort(axes[d]->begin(), axes[d]->end());
        axes[d]->erase(std::unique(axes[d]->begin(), axes[d]->end()), axes[d]->end());
    }
    require(q.z.back() == lid.hi[2] && q.x.front() == lid.lo[0] && q.x.back() == lid.hi[0] &&
                q.y.front() == lid.lo[1] && q.y.back() == lid.hi[1],
            "lid does not cover exterior top boundary");
    std::size_t cells = 1;
    for (auto axis : axes) {
        require(axis->size() - 1 <= default_max_cells / cells, "assembled cell budget exceeded");
        cells *= axis->size() - 1;
    }
    const auto air = static_cast<std::uint32_t>(q.materials.size());
    q.materials.push_back({Tensor::diag3, {rb1::air_k_W_mK, rb1::air_k_W_mK, rb1::air_k_W_mK}});
    q.material.assign(cells, air);
    q.direction.assign(cells, 0);
    auto index = [](const Field& axis, double c) {
        return static_cast<std::size_t>(std::upper_bound(axis.begin(), axis.end(), c) -
                                        axis.begin() - 1);
    };
    std::size_t cell = 0;
    for (std::size_t i = 0; i + 1 < q.x.size(); ++i)
        for (std::size_t j = 0; j + 1 < q.y.size(); ++j)
            for (std::size_t k = 0; k + 1 < q.z.size(); ++k, ++cell) {
                const Triple c{std::midpoint(q.x[i], q.x[i + 1]),
                               std::midpoint(q.y[j], q.y[j + 1]),
                               std::midpoint(q.z[k], q.z[k + 1])};
                if (contains(board_lo, board_hi, c)) {
                    const auto old = (index(p.x, c[0]) * (p.y.size() - 1) + index(p.y, c[1])) *
                                         (p.z.size() - 1) +
                                     index(p.z, c[2]);
                    q.material[cell] = p.material[old];
                    q.direction[cell] = p.direction.empty() ? 0 : p.direction[old];
                }
                for (const auto& b : bodies)
                    if (contains(b.lo, b.hi, c))
                        q.material[cell] = b.material;
            }
    q.boundaries.assign(6, {BoundaryKind::adiabatic, 0, 0});
    q.boundaries[5] = {BoundaryKind::convective, rb1::top_ambient_K, rb1::top_h_W_m2K};
    q.sources.clear();
    q.surface_sources = {
        {silicon.lo, {silicon.hi[0], silicon.hi[1], silicon.lo[2]}, rb1::silicon_power_W}};
    p = std::move(q);
}
J conditions(const char* path, Problem& p, std::string_view mapped_sha) {
    auto j = read_json(path);
    const auto profile = j.at("profile").as<std::string>();
    if (profile == "rb1_first_run") {
        keys(j, {"schema", "profile", "assembly"});
        require(j.at("schema").as<std::string>() == "chipcae.thermal-conditions/1",
                "unsupported conditions version");
        j["validated_assembly"] = real_assembly(j.at("assembly"), path, mapped_sha, p);
        return j;
    }
    keys(j, {"schema", "profile", "boundaries", "surface_sources"});
    require(j.at("schema").as<std::string>() == "chipcae.thermal-conditions/1",
            "unsupported conditions version");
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
    auto declared = conditions(argv[2], p, after->hex);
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
    receipt["validation_profile"] = declared.at("profile").as<std::string>() == "synthetic"
                                        ? "synthetic_explicit_surface_source"
                                        : "rb1_first_run";
    if (declared.at("profile").as<std::string>() == "rb1_first_run") {
        require(std::abs(r.balance.input_W - rb1::silicon_power_W) <= rb1::balance_abs_W &&
                    std::abs(r.balance.side_W[5] - rb1::silicon_power_W) <= rb1::balance_abs_W,
                "RB1 silicon input/lid output must be 30 W");
        for (std::size_t side = 0; side < 5; ++side)
            require(std::abs(r.balance.side_W[side]) <= rb1::balance_abs_W,
                    "RB1 adiabatic side has nonzero heat flow");
        receipt["qualification"] = std::string(rb1::qualification);
        receipt["assembly_sha256"] = declared.at("assembly").at("sha256");
        const auto& index = receipt.at("receipt").at("index_xyz");
        receipt["receipt"]["cv_id"] =
            (index[0].as<std::size_t>() * (p.y.size() - 1) + index[1].as<std::size_t>()) *
                (p.z.size() - 1) +
            index[2].as<std::size_t>();
        receipt["receipt"]["temperature_C"] =
            receipt.at("receipt").at("temperature_K").as<double>() - 273.15;
    }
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
