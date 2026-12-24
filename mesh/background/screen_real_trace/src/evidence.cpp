#include "chipcae/io/file_sha256.hpp"
#include "chipcae/solvers/struct_thermal/mapped_file.hpp"
#include "detail.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <set>

namespace chipcae::mesh::screen_real_trace {
using namespace detail;
namespace {
// JCS uses the shortest round-trip binary64 significand and ECMAScript
// decimal placement. std::to_chars alone uses different exponent cutoffs.
std::string decimal(double value) {
    if (!std::isfinite(value))
        invalid("evidence", "non-finite JSON number");
    if (value == 0)
        return "0";
    char buffer[48];
    auto r = std::to_chars(
        buffer, buffer + sizeof(buffer), std::abs(value), std::chars_format::scientific);
    if (r.ec != std::errc{})
        invalid("evidence", "cannot format binary64");
    std::string digits(buffer, r.ptr);
    auto split = digits.find('e');
    int exponent = std::stoi(digits.substr(split + 1));
    digits.resize(split);
    std::string sign = value < 0 ? "-" : "";
    if (exponent < -6 || exponent >= 21)
        return sign + digits + (exponent >= 0 ? "e+" : "e") + std::to_string(exponent);
    if (digits.size() > 1)
        digits.erase(1, 1);
    if (exponent < 0)
        return sign + "0." + std::string(-exponent - 1, '0') + digits;
    auto point = static_cast<std::size_t>(exponent + 1);
    if (point >= digits.size())
        digits.resize(point, '0');
    else
        digits.insert(point, ".");
    return sign + digits;
}

void quote(std::string& out, std::string_view text) {
    constexpr std::string_view hex = "0123456789abcdef";
    out += '"';
    for (unsigned char c : text) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 32) {
                out += "\\u00";
                out += hex[c >> 4];
                out += hex[c & 15];
            } else
                out += static_cast<char>(c);
        }
    }
    out += '"';
}

void encode(std::string& out, const Json& j) {
    if (j.is_object()) {
        // All signed object keys are fixed ASCII schema keys, so jsoncons'
        // sorted object order is also the RFC 8785 UTF-16 key order.
        out += '{';
        bool first = true;
        for (const auto& item : j.object_range()) {
            if (!first)
                out += ',';
            first = false;
            quote(out, item.key());
            out += ':';
            encode(out, item.value());
        }
        out += '}';
    } else if (j.is_array()) {
        out += '[';
        for (std::size_t i = 0; i < j.size(); ++i) {
            if (i)
                out += ',';
            encode(out, j.at(i));
        }
        out += ']';
    } else if (j.is_string())
        quote(out, j.as_string_view());
    else if (j.is_number())
        out += decimal(j.as<double>());
    else if (j.is_bool())
        out += j.as<bool>() ? "true" : "false";
    else
        out += "null";
}

Json file_ref(const fs::path& stage, const std::string& name, RunEvidenceV1& cost) {
    auto hash = io::file_sha256(stage / name);
    if (!hash)
        integrity("output", "cannot hash " + name);
    cost.exchange_bytes += hash->bytes;
    return object(
        {{"path", name}, {"length", hash->bytes}, {"sha256", hash->hex}, {"algorithm", "sha256"}});
}

Json write_arrays(const fs::path& stage,
                  const ManifestV1& m,
                  const ProjectionV1& p,
                  RunEvidenceV1& cost) {
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
    static_assert(sizeof(std::array<double, 3>) == 3 * sizeof(double));
    write_file(stage / "per-hole-attribution.csv", p.attribution_csv);
    write_file(stage / "attribution-counts.json", canonical(p.attribution_counts) + "\n");
    fs::create_directory(stage / "arrays");
    Json refs;
    auto put = [&](const std::string& name,
                   const auto& values,
                   const std::string& dtype,
                   const Json& shape) {
        const auto path = "arrays/" + name + ".bin";
        const auto* start = reinterpret_cast<const char*>(values.data());
        auto size = values.size() * sizeof(values.front());
        if constexpr (std::endian::native == std::endian::little) {
            write_file(stage / path, {start, size});
        } else {
            auto stride = static_cast<std::size_t>(dtype.back() - '0');
            std::string bytes(start, size);
            for (std::size_t i = 0; i < size; i += stride)
                std::reverse(bytes.data() + i, bytes.data() + i + stride);
            write_file(stage / path, bytes);
        }
        auto ref = file_ref(stage, path, cost);
        ref["shape"] = shape;
        ref["order"] = "C";
        ref["dtype"] = dtype;
        refs[name] = std::move(ref);
    };
    const auto& [x, y, z] = m.axes_m;
    put("x_m", x, "<f8", array({x.size()}));
    put("y_m", y, "<f8", array({y.size()}));
    put("z_m", z, "<f8", array({z.size()}));
    put("layer_volume_m3", p.layer_volume_m3, "<f8", array({m.layers.size()}));
    put("k_W_mK", p.materials, "<f8", array({p.materials.size(), 3}));
    auto shape = p.native_order ? array({x.size() - 1, y.size() - 1, z.size() - 1})
                                : array({y.size() - 1, x.size() - 1, z.size() - 1});
    put("material", p.material, "<u4", shape);
    put("fraction", p.fraction, "<f8", shape);
    put("vertical_fraction", p.vertical_fraction, "<f8", shape);
    put("through", p.through, "|u1", shape);
    put("direction", p.direction, "|u1", shape);
    put("unconfirmed", p.unconfirmed, "|u1", shape);
    return refs;
}

Json node(const std::string& name, const std::string& source, const Json& deps, const Json& data) {
    constexpr auto version = "screen-c14n/1";
    const auto preimage =
        array({"trace-" + name, version, object({{"depends_on", deps}, {"data", data}})});
    return object({{"version", version},
                   {"source", source},
                   {"depends_on", deps},
                   {"sha256", digest(canonical(preimage))}});
}

Json material_evidence(const Json& j, const ProjectionV1& p) {
    Json layout, equivalent, projection;
    for (auto key : {"source", "layers", "connection_source", "connections"})
        layout[key] = j.at(key);
    for (auto key : {"materials", "representation"})
        equivalent[key] = j.at(key);
    for (const auto& item : j.at("arrays").object_range()) {
        Json rec;
        for (auto key : {"shape", "dtype", "order", "length", "sha256"})
            rec[key] = item.value().at(key);
        projection[item.key()] = std::move(rec);
    }
    Json result;
    result["layout"] = node("layout",
                            "ECAD and connection inventory",
                            array({j.at("originals").at(0).at("sha256")}),
                            layout);
    result["equivalent"] =
        node("equivalent",
             "material map and scalar conductivity",
             array({result.at("layout").at("sha256"), j.at("material_map").at("sha256")}),
             equivalent);
    result["projection"] = node("projection",
                                p.native_order ? "trace-mapping/1 native [nx,ny,nz]"
                                               : "trace-mapping/1 in I25 cell order",
                                array({result.at("equivalent").at("sha256")}),
                                projection);
    if (j.contains("recovery"))
        result["recovery"] =
            node("recovery",
                 j.at("recovery").at("logical_name").as<std::string>(),
                 array({result.at("projection").at("sha256"), j.at("recovery").at("sha256")}),
                 Json{});
    else
        result["recovery"] = Json::null();
    result["applicability"] = "Offline ECAD projection on the supplied grid only";
    result["risks"] = Json(jsoncons::json_array_arg, p.risks.begin(), p.risks.end());
    return result;
}

std::set<fs::path> contents(const fs::path& dir) {
    std::set<fs::path> files;
    for (const auto& item : fs::recursive_directory_iterator(dir)) {
        if (item.is_symlink() || (!item.is_regular_file() && !item.is_directory()))
            integrity("output", "unexpected entry");
        files.insert(item.path().lexically_relative(dir));
    }
    return files;
}

// Recompute in private staging. A replay must match the complete inventory,
// sealed report and all file contents. Timings belong to the original run.
void publish(const fs::path& stage, const fs::path& output, Json& report) {
    if (fs::is_symlink(output))
        integrity("output", "refusing a symlink");
    if (fs::exists(stage / "component-views.json")) {
        const auto views = read_file(stage / "component-views.json", "component-views");
        report["component_views"] = object({{"path", "component-views.json"},
                                            {"length", views.size()},
                                            {"sha256", digest(views)}});
    }
    bool replay = fs::exists(output) && !fs::is_empty(output);
    if (replay) {
        if (!fs::is_directory(output))
            integrity("output", "directory required");
        const auto files = contents(output);
        auto expected = contents(stage);
        expected.emplace("evidence.json");
        expected.emplace("evidence.sha256");
        if (files != expected)
            integrity("output", "inventory mismatch");
        auto bytes = read_file(output / "evidence.json", "output");
        if (digest(bytes) + "\n" != read_file(output / "evidence.sha256", "output"))
            integrity("output", "evidence digest mismatch");
        auto prior = parse_json(bytes, "output");
        report.at("cost").at("wall_s") = prior.at("cost").at("wall_s");
        if (canonical(report) + "\n" != bytes)
            integrity("output", "conflicting evidence");
        for (const auto& name : contents(stage)) {
            if (fs::is_directory(stage / name))
                continue;
            const auto left = io::file_sha256(stage / name), right = io::file_sha256(output / name);
            if (!left || !right || left->hex != right->hex)
                integrity("output", "content mismatch " + name.string());
        }
        return;
    }
    const auto bytes = canonical(report) + "\n";
    write_file(stage / "evidence.json", bytes);
    write_file(stage / "evidence.sha256", digest(bytes) + "\n");
    // Sibling directories are on the same filesystem. A concurrent writer
    // cannot replace a nonempty directory with rename.
    fs::rename(stage, output);
}
} // namespace

std::string detail::canonical(const Json& value) {
    std::string out;
    encode(out, value);
    return out;
}

Expected<bool> write_evidence(const fs::path& stage,
                              const fs::path& output,
                              const ManifestV1& m,
                              const ProjectionV1* p,
                              RunEvidenceV1& cost) try {
    auto start = Clock::now();
    if (m.missing.empty() != (p != nullptr))
        invalid("output", "inconsistent projection state");
    Json report = m.inventory;
    report["schema"] = "chipcae.screen-trace-evidence/1";
    report["manifest_sha256"] = m.manifest_sha256;
    report["algorithm"] = "sha256";
    report["status"] = "UNVERIFIED";
    report["eligible"] = false;
    report["real_board_status"] = "UNVERIFIED";
    report["screen_sources"] = "UNVERIFIED";
    report["thermal_solve_count"] = 0;
    Json missing = array();
    auto add = [&](const std::string& field, const std::string& owner) {
        missing.push_back(object({{"field", field}, {"owner", owner}, {"status", "UNVERIFIED"}}));
    };
    for (const auto& field : m.missing)
        add(field, field == "authorization" ? "board owner" : "ECAD provider");
    add("checker_lock", "solver and independent verification leads");
    add("copper_volume", "Zhiwei");
    add("connectivity", "Zhiwei");
    if (!m.inventory.contains("recovery"))
        add("recovery", "recovery rule provider");
    if (m.inventory.at("source").at("kind").as<std::string>() == "synthetic")
        add("real_board", "board owner");
    report["missing"] = std::move(missing);
    if (p) {
        report["import_products"] = object({{"stack", file_ref(stage, m.stack_name, cost)},
                                            {"polyset", file_ref(stage, m.polyset_name, cost)}});
        report["mapper"] = p->mapper;
        report["arrays"] = write_arrays(stage, m, *p, cost);
        report["per_hole_attribution"] = file_ref(stage, "per-hole-attribution.csv", cost);
        report["attribution_counts"] = file_ref(stage, "attribution-counts.json", cost);
        report["material_evidence"] = material_evidence(report, *p);
        if (p->native_order) {
            namespace st = solvers::struct_thermal;
            auto problem = st::mapped_problem(m.representation == "diag3" ? st::Tensor::diag3
                                                                          : st::Tensor::scalar,
                                              m.axes_m[0],
                                              m.axes_m[1],
                                              m.axes_m[2],
                                              p->materials,
                                              p->material,
                                              p->direction,
                                              p->mapper.at("direction_count").as<std::size_t>());
            if (!problem)
                return problem.error();
            auto saved = st::write_mapped_file(stage / "mapped_problem.txt", problem.value());
            if (!saved)
                return saved.error();
            report["mapped_problem"] = file_ref(stage, "mapped_problem.txt", cost);
        }
    } else {
        report.erase("import_products");
    }
    cost.write_s = seconds(start);
    report["cost"] = object({{"cells", p ? m.cells : 0},
                             {"input_bytes", m.input_bytes},
                             {"exchange_bytes", cost.exchange_bytes},
                             {"wall_s",
                              object({{"load", cost.load_s},
                                      {"import", cost.import_s},
                                      {"mapping", cost.mapping_s},
                                      {"write", cost.write_s}})}});
    publish(stage, output, report);
    return true;
} catch (const Error& error) {
    return error;
} catch (const std::exception& error) {
    return Error{"output", std::string("INTEGRITY_FAILED ") + error.what()};
}
} // namespace chipcae::mesh::screen_real_trace
