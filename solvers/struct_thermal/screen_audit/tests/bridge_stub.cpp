#include "chipcae/solvers/struct_thermal/screen_audit/v1.hpp"

#include <iostream>
#include <iterator>
#include <jsoncons/json.hpp>
#include <string>
using jsoncons::json;
struct Value {
    json value;
    template <class T>
    Value(const T& v) : value(jsoncons::json_type_traits<json, T>::to_json(v)) {}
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
