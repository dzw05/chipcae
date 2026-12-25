#include "chipcae/solvers/struct_thermal/screen_audit/structured_v1.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <jsoncons/json.hpp>
#include <set>
#include <string>
using jsoncons::json;
struct Value {
    json value;
    template <class T>
    Value(const T& v) : value(v) {}
    template <std::size_t N>
    Value(const char (&v)[N]) : value(std::string(v)) {}
};
json object(std::initializer_list<std::pair<std::string, Value>> fields) {
    json r;
    for (const auto& f : fields)
        r[f.first] = f.second.value;
    return r;
}
namespace audit = chipcae::solvers::struct_thermal::screen_audit::v1;
// Test transport only. Numerical operations use the versioned leaf library.
json dispatch(const json& request) {
    const auto op = request.at("op").as<std::string>();
    const auto& in = request.at("input");
    json out;
    if (op == "checked_shape" || op == "adapt_indices" || op == "enumerate_faces") {
        std::array<std::size_t, 3> n;
        if (op == "enumerate_faces")
            n = {in.at("x_m").size() - 1, in.at("y_m").size() - 1, in.at("z_m").size() - 1};
        else
            n = in.at("shape").as<std::array<std::size_t, 3>>();
        std::size_t count = 0;
        auto error = audit::checked_shape(n, count);
        out["accepted"] = !error;
        if (error)
            return out;
        if (op == "adapt_indices") {
            auto values = in.at("values").as<std::vector<double>>();
            std::vector<double> dest(values.size());
            auto from = in.at("from").as<std::string>(), to = in.at("to").as<std::string>();
            if (!((from == "prototype-ijk/1" && to == "contract-jik/1") ||
                  (to == "prototype-ijk/1" && from == "contract-jik/1")))
                return object({{"error", "unsupported order"}});
            error = audit::permute(n, values, from == "prototype-ijk/1", dest);
            if (error)
                return object({{"error", error.reason}});
            out["values"] = dest;
        }
        if (op == "enumerate_faces") {
            json faces = json::array();
            error = audit::enumerate(n, [&](const audit::Face& f) {
                faces.push_back(object({{"axis", f.axis},
                                        {"j", f.j},
                                        {"i", f.i},
                                        {"k", f.k},
                                        {"lo", f.lo},
                                        {"hi", f.hi},
                                        {"side", f.side}}));
                return audit::Error{};
            });
            if (error)
                return object({{"error", error.reason}});
            out["faces"] = std::move(faces);
        }
        return out;
    }
    if (op == "recover_internal") {
        auto r = audit::recover_internal(in.at("g1").as<double>(),
                                         in.at("g2").as<double>(),
                                         in.at("x1").as<double>(),
                                         in.at("x2").as<double>());
        return object({{"xf", r.xf}, {"out_lo_W", r.out_lo_W}, {"out_hi_W", r.out_hi_W}});
    }
    if (op == "recover_boundary") {
        auto side = in.at("side").as<std::string>();
        unsigned code = side == "bottom" ? 5 : side == "top" ? 6 : 1;
        auto r = audit::recover_boundary(code,
                                         in.at("g_cell").as<double>(),
                                         in.at("hA").as<double>(),
                                         in.at("x_cell").as<double>(),
                                         in.at("reference_K").as<double>(),
                                         in.at("bottom_K").as<double>(),
                                         in.at("ambient_K").as<double>());
        return object({{"diag", r.diag},
                       {"rhs", r.rhs},
                       {"xf", r.xf},
                       {"out_W", r.out_W},
                       {"halfcell_source", "axes+block_tensor"}});
    }
    if (op == "synthetic_compare") {
        auto name = in.at("gate").as<std::string>();
        audit::Gate gate = name == "residual" ? audit::Gate::residual
                           : name == "cell"   ? audit::Gate::cell
                           : name == "global" ? audit::Gate::global
                                              : audit::Gate::side;
        return object({{"pass", audit::compare(gate, in.at("value").as<double>())}});
    }
    if (op == "replay") {
        auto rhs = in.at("rhs_W").as<std::vector<double>>(),
             x = in.at("x_K").as<std::vector<double>>();
        std::vector<audit::Edge> edges;
        std::vector<audit::BoundaryTerm> boundary;
        if (in.contains("edges"))
            for (const auto& e : in.at("edges").array_range())
                edges.push_back(
                    {e[0].as<std::size_t>(), e[1].as<std::size_t>(), e[2].as<double>()});
        if (in.contains("boundary"))
            for (const auto& b : in.at("boundary").array_range())
                boundary.push_back({b[0].as<std::size_t>(), b[1].as<double>(), b[2].as<double>()});
        if (in.contains("diag")) {
            auto d = in.at("diag").as<std::vector<double>>();
            for (std::size_t c = 0; c < d.size(); ++c)
                boundary.push_back({c, d[c], 0});
        }
        audit::Replay r;
        auto e = audit::replay({rhs, x, edges, boundary, false, in.at("native_exit").as<int>()}, r);
        if (e)
            return object({{"error", e.reason}});
        return object({{"zero_rhs", r.zero_rhs}, {"pass", r.pass}, {"residual_W", r.residual}});
    }
    if (op == "write_audit") {
        auto path = in.at("path").as<std::string>();
        auto values = in.at("x_K").as<std::vector<double>>();
        auto e = audit::write_f8(path, values, in.at("chunk_size").as<std::size_t>());
        if (e)
            return object({{"error", e.reason}});
        return object({{"path", path}});
    }
    if (op == "validate") {
        for (const auto* key : {"reference_K", "method", "order", "mg", "binding", "tensor_kind"})
            if (!in.contains(key))
                return object({{"accepted", false}, {"reason", "missing field"}});
        if (in.at("method").as<std::string>() != "cc_struct_tpfa/1" ||
            in.at("temperature_kind").as<std::string>() != "absolute_K" ||
            in.at("equation_unit").as<std::string>() != "W" || in.contains("row_off"))
            return object({{"accepted", false}, {"reason", "method, units or forbidden CSR"}});
        if (!in.at("mg").at("arrays").empty())
            return object({{"accepted", false}, {"reason", "referenced mg arrays not supplied"}});
        audit::GridInputV1 g;
        g.axes = {in.at("x_m").as<std::vector<double>>(),
                  in.at("y_m").as<std::vector<double>>(),
                  in.at("z_m").as<std::vector<double>>()};
        g.rhs = in.at("rhs_W").as<std::vector<double>>();
        g.x = in.at("x_K").as<std::vector<double>>();
        g.source = in.at("source_W").as<std::vector<double>>();
        g.volume = in.at("volume_m3").as<std::vector<double>>();
        g.block_id = in.at("block_id").as<std::vector<std::size_t>>();
        g.tensor = in.at("block_tensor").as<std::vector<std::size_t>>();
        for (const auto& r : in.at("block_region").array_range()) {
            if (r.as<long long>() < 0)
                return object({{"accepted", false}, {"reason", "negative region"}});
            g.region.push_back(r.as<std::size_t>());
        }
        g.bounds = in.at("block_bounds").as<std::vector<std::array<std::size_t, 6>>>();
        g.tensor_kind = in.at("tensor_kind").as<std::vector<std::size_t>>();
        g.conductivity = in.at("tensor_diag_W_mK").as<std::vector<std::array<double, 3>>>();
        if (in.contains("cv_dof"))
            g.cv_dof = in.at("cv_dof").as<std::vector<std::size_t>>();
        if (in.contains("boundary_cv"))
            g.boundary_cv = in.at("boundary_cv").as<std::vector<std::size_t>>();
        if (in.contains("boundary_side"))
            g.boundary_side = in.at("boundary_side").as<std::vector<std::size_t>>();
        auto e = audit::validate(g);
        return object({{"accepted", !e}, {"reason", e.reason}});
    }
    if (op == "check_halfcell") {
        auto axis = in.at("axis").as<std::size_t>();
        auto a = in.at("k1").as<std::array<double, 3>>(),
             b = in.at("k2").as<std::array<double, 3>>();
        if (axis > 2)
            return object({{"error", "axis"}});
        auto production = in.at("production_G").as<double>();
        auto r = audit::check_halfcell(in.at("area_m2").as<double>(),
                                       in.at("d1_m").as<double>(),
                                       in.at("d2_m").as<double>(),
                                       a[axis],
                                       b[axis],
                                       production);
        return object({{"g1", r.g1},
                       {"g2", r.g2},
                       {"G", r.G},
                       {"production_G", production},
                       {"difference", r.difference},
                       {"status", "UNVERIFIED"},
                       {"reason", "no independently signed halfcell tolerance"},
                       {"owner", "Zhiwei"}});
    }
    if (op == "balance" || op == "argmax_balance") {
        std::array<double, 6> sides{};
        std::vector<double> source, cells, jumps;
        double rated = 0;
        if (op == "balance") {
            sides = in.at("side_W").as<std::array<double, 6>>();
            source = in.at("source_W").as<std::vector<double>>();
            rated = in.at("rated_input_W").as<double>();
        }
        if (in.contains("balance_W"))
            cells = in.at("balance_W").as<std::vector<double>>();
        if (in.contains("cell_balance_W"))
            cells = in.at("cell_balance_W").as<std::vector<double>>();
        if (in.contains("internal_jump_W"))
            jumps = in.at("internal_jump_W").as<std::vector<double>>();
        auto r = audit::balance(sides, source, rated, cells, jumps);
        return object({{"side_pass", r.side_pass},
                       {"global_W", r.global},
                       {"external_minus_injected_W", r.external_minus_injected},
                       {"cv_id", r.argmax},
                       {"cell_sum_W", r.cell_sum},
                       {"internal_jump_sum_W", r.internal_jump_sum}});
    }
    if (op == "source_overlap") {
        double watts = in.at("power_W").as<double>();
        if (in.contains("overlap_centroid_m")) {
            auto r = audit::source_moments(watts,
                                           in.at("overlap_centroid_m").as<std::array<double, 3>>(),
                                           in.at("cv_centroid_m").as<std::array<double, 3>>());
            return object({{"geometry_moment_Wm", r.geometry}, {"load_moment_Wm", r.load}});
        }
        double volume = in.contains("die_volume_m3") ? in.at("die_volume_m3").as<double>()
                                                     : in.at("volume_m3").as<double>();
        if (volume < 0 || !std::isfinite(volume) || !std::isfinite(watts))
            return object({{"error", "invalid source"}});
        std::array<double, 2> ax{0, volume}, unit{0, 1};
        std::array<audit::SourceBoxV1, 1> boxes{{{{0, 0, 0}, {volume, 1, 1}, 0}}};
        std::array<audit::SourceInjectionV1, 1> injections{{{0, 0, watts}}};
        double retained = 0;
        auto e = audit::source_intersections(
            {ax, unit, unit}, boxes, injections, [&](const audit::SourceIntersectionV1& r) {
                retained += r.volume_m3;
                return audit::Error{};
            });
        if (e)
            return object({{"error", e.reason}});
        return object({{"retained_geometry_m3", retained}});
    }
    if (op == "exact_roundtrip") {
        audit::ExactValue r;
        auto e = audit::exact_roundtrip(
            in.at("hex").as<std::string>(), in.at("width").as<std::size_t>(), r);
        if (e)
            return object({{"error", e.reason}});
        return object({{"hex", r.hex}, {"width", r.width}, {"f8_hex", r.f8_hex}});
    }
    if (op == "check_evidence") {
        json result = in;
        result["eligible"] = false;
        if (in.contains("code") && in.contains("contract") && in.at("code") != in.at("contract"))
            result["status"] = "CONFLICT";
        else if (!in.contains("status") || in.at("status").as<std::string>() != "UNVERIFIED") {
            result["status"] = "UNVERIFIED";
            result["reason"] = "independent method signatures not supplied";
        }
        return result;
    }
    if (op == "publish") {
        const auto error = audit::validate_publication_lock(in.at("lock").to_string(),
                                                            in.at("method").as<std::string>());
        return object(
            {{"status", error ? "REJECTED" : "UNVERIFIED"},
             {"executable", false},
             {"eligible", false},
             {"reason",
              error ? error.reason : "external signature and inventory verification unavailable"}});
    }
    if (op == "persist_or_read") {
        const auto start = std::chrono::steady_clock::now();
        audit::Error error;
        if (in.contains("logical_names")) {
            auto path = std::filesystem::temp_directory_path() /
                        ("audit-names-" + std::to_string(start.time_since_epoch().count()) + ".h5");
            {
                auto sink = audit::make_hdf5_sink(path.string(), 7, error);
                const std::array<std::size_t, 1> shape{1};
                if (sink)
                    for (const auto& name : in.at("logical_names").array_range()) {
                        error = sink->begin(name.as<std::string>(), "f8", shape);
                        if (error)
                            break;
                    }
            }
            std::filesystem::remove(path);
        } else if (in.contains("path")) {
            auto values = in.at("x_K").as<std::vector<double>>();
            error = audit::write_f8(in.at("path").as<std::string>(), values, 7);
        } else if (in.contains("bytes_hex")) {
            auto path =
                std::filesystem::temp_directory_path() /
                ("audit-truncated-" + std::to_string(start.time_since_epoch().count()) + ".h5");
            auto hex = in.at("bytes_hex").as<std::string>();
            std::ofstream file(path, std::ios::binary);
            for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
                file.put(static_cast<char>(std::stoul(hex.substr(i, 2), nullptr, 16)));
            file.close();
            error = audit::probe_hdf5(path.string());
            std::filesystem::remove(path);
        } else
            error = {"persist", "missing input"};
        double elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        return object({{"accepted", !error},
                       {"failure_cost_retained", static_cast<bool>(error)},
                       {"wall_s", elapsed},
                       {"reason", error.reason}});
    }
    if (op == "compare_signatures" || op == "signature_mutation") {
        // Test-local preimage construction. Compare actual dependency values, never a
        // response selected from the operation name. Digest persistence is separate.
        auto before = op == "compare_signatures" ? in.at("before") : in.at("baseline");
        auto after = before;
        if (op == "compare_signatures") {
            after["source_W"] = in.at("after_source_W");
            after["rhs_W"] = in.at("after_source_W");
        } else {
            auto change = in.at("change").as<std::string>();
            if (change == "axes")
                after["x_m"][1] = 1.25;
            else if (change == "tensor")
                after["tensor_diag_W_mK"][0][0] = 3.;
            else if (change == "G")
                after["gx_W_K"] = std::vector<double>{1.};
            else if (change == "PC")
                after["mg"]["pc"] = "zline";
            else if (change == "tolerance")
                after["tolerance"] = 1e-12;
            else if (change == "transfer")
                after["mg"]["transfer"] = "changed/1";
            else if (change == "threads")
                after["threads"] = 2;
            else
                return object({{"error", "unknown mutation"}});
        }
        auto operator_before = before, operator_after = after;
        for (const auto* key : {"rhs_W", "x_K", "source_W"}) {
            operator_before.erase(key);
            operator_after.erase(key);
        }
        std::string old_digest, new_digest;
        auto old_error =
            audit::canonical_digest("operator", operator_before.to_string(), old_digest);
        auto new_error =
            audit::canonical_digest("operator", operator_after.to_string(), new_digest);
        if (old_error || new_error)
            return object({{"error", old_error ? old_error.reason : new_error.reason}});
        bool rhs_same = before.at("rhs_W") == after.at("rhs_W");
        bool operator_same = old_digest == new_digest;
        return object({{"operator_same", operator_same},
                       {"rhs_same", rhs_same},
                       {"solution_reusable", rhs_same && operator_same}});
    }
    return object(
        {{"error", "NOT_IMPLEMENTED"}, {"reason", "remaining audit components not implemented"}});
}
int main() {
    const std::string request{std::istreambuf_iterator<char>{std::cin},
                              std::istreambuf_iterator<char>{}};
    try {
        std::cout << dispatch(json::parse(request)) << '\n';
    } catch (const std::exception& e) {
        std::cout << object({{"accepted", false}, {"error", e.what()}}) << '\n';
    }
}
