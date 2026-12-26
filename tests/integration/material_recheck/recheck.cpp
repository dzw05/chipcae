#include "recheck.hpp"

#include <algorithm>
#include <charconv>
#include <chipcae/jobmgr/local_paths.hpp>
#include <chipcae/material/screen_diag3/v1.hpp>
#include <chipcae/solvers/struct_thermal/trace_adapter.hpp>
#include <cmath>
#include <stdexcept>
namespace material_recheck {
std::string digest(const J& x) {
    return chipcae::jobmgr::sha256_hex(x.to_string());
}
J produce(const Request& q, bool recovery) {
    J r = J::object();
    r["projection_rechecked"] = false;
    r["recovery_rechecked"] = false;
    std::string stage = "context";
    try {
        auto need = [](bool ok, const std::string& why) {
            if (!ok)
                throw std::runtime_error(why);
        };
        need(!q.after_version.empty() && !q.after_source.empty(), "missing after version/source");
        need(std::isfinite(q.bottom_K) && std::isfinite(q.ambient_K) && std::isfinite(q.h),
             "missing boundary context");
        stage = "map_traces";
        auto mapped = tr::map_traces(
            q.stack, q.poly, q.columns, q.conductivity, q.grid, tr::Kind::diag3, q.raw_layout);
        need(bool(mapped), mapped ? "" : mapped.error().reason);
        stage = "adapt_v1";
        auto c = q.context;
        need(c.material_evidence.has_value(), "missing evidence");
        J e = J::object();
        for (const auto& [name, record] : c.material_evidence->records) {
            if (!record) {
                e[name] = J::null();
                continue;
            }
            J v = J::object();
            v["version"] = record->version;
            v["source"] = record->source;
            v["sha256"] = record->sha256;
            v["depends_on"] = record->depends_on;
            e[name] = v;
        }
        e["applicability"] = c.material_evidence->applicability;
        e["risks"] = c.material_evidence->risks.value_or(std::vector<std::string>{});
        for (auto& [name, record] : c.material_evidence->records)
            if (name == "equivalent" && record)
                record->source = q.after_source;
        auto adapted = sl::adapt_v1(q.model, c);
        need(adapted.projection.has_value(),
             adapted.diagnostics.empty() ? "missing projection"
                                         : adapted.diagnostics.front().reason);
        stage = "adapt_v1 returned / mapped_problem";
        const auto& p = *adapted.projection;
        need(p.x_m == q.grid.x && p.y_m == q.grid.y && p.z_m == q.grid.z,
             "producer grids disagree");
        // Both producers must describe the same per-cell material, not merely nonempty fields.
        auto problem = th::mapped_problem(mapped.value());
        need(bool(problem), problem ? "" : problem.error().reason);
        auto physical = problem.value();
        for (const auto& b : p.partitions) {
            auto m = std::find_if(p.materials.begin(), p.materials.end(), [&](const auto& v) {
                return v.id == b.material;
            });
            need(m != p.materials.end(), "missing partition material");
            for (auto i = b.bounds[0]; i < b.bounds[1]; ++i)
                for (auto j = b.bounds[2]; j < b.bounds[3]; ++j)
                    for (auto k = b.bounds[4]; k < b.bounds[5]; ++k) {
                        auto id = (i * (q.grid.y.size() - 1) + j) * (q.grid.z.size() - 1) + k;
                        need(physical.materials.at(physical.material.at(id)).k == m->conductivity,
                             "producer materials disagree");
                    }
        }
        physical.sources = q.sources;
        physical.bottom_K = q.bottom_K;
        physical.ambient_K = q.ambient_K;
        physical.h = q.h;
        stage = "construct physics JSON";
        J physics = J::object();
        physics["mapping"] = mapped.value().signature;
        physics["bottom_K"] = q.bottom_K;
        physics["ambient_K"] = q.ambient_K;
        physics["h"] = q.h;
        physics["sources"] = J::array();
        for (const auto& s : q.sources) {
            J v = J::object();
            v["lo"] = s.lo;
            v["hi"] = s.hi;
            v["watts"] = s.watts;
            physics["sources"].push_back(v);
        }
        J before = physics;
        before["version_context"] = q.after_version;
        before["k_W_mK"] = physical.materials.at(0).k[0];
        before["material_evidence"] = e;
        J pair = J::object();
        pair["op"] = "provenance_pair";
        pair["before"] = before;
        pair["after_source"] = q.after_source;
        stage = "leaf bindings";
        auto bindings = chipcae::material::screen_diag3::v1::evaluate(pair, {});
        need(bindings.at("status").as<std::string>() == "PASS", "leaf validation failed");
        stage = "serialize projection";
        J projection = J::object();
        projection["adapted_cells"] = (p.x_m.size()-1) * (p.y_m.size()-1) *
                                       (p.z_m.size()-1);
        projection["mapping"] = mapped.value().signature;
        projection["adapted_sha256"] = chipcae::jobmgr::sha256_hex(sl::serialize_v1(p));
        r["pair"] = pair;
        r["projection"] = projection;
        if (!recovery)
            return r;
        stage = "solve/audit";
        J faces = J::array();
        th::Options opts;
        opts.face = [&](const th::Face& f) {
            J v = J::array();
            v.push_back(f.cell);
            v.push_back(f.axis);
            v.push_back(f.side);
            v.push_back(f.rise);
            v.push_back(f.out_W);
            v.push_back(f.neighbor_out_W);
            faces.push_back(v);
        };
        auto solved = th::solve(physical, opts);
        need(bool(solved), solved ? "" : solved.error().reason);
        const auto& s = solved.value();
        need(!s.rise.empty() && !faces.empty(), "missing recovery output");
        J field = J::object();
        field["rise"] = s.rise;
        field["reference_K"] = s.reference_K;
        J result = J::object();
        result["field"] = field;
        result["faces"] = faces;
        result["cell_W"] = s.balance.cell_W;
        result["residual"] = s.true_relative_residual;
        J evidence = J::object();
        evidence["after"] = bindings.at("after");
        evidence["version"] = q.after_version;
        evidence["physics"] = physics;
        evidence["projection_sha256"] = digest(projection);
        evidence["field_sha256"] = digest(field);
        evidence["result_hash"] = digest(result);
        r = bindings;
        r["projection_rechecked"] = true;
        r["recovery_rechecked"] = true;
        r["projection"] = projection;
        r["field"] = field;
        r["result"] = result;
        r["evidence"] = evidence;
        r["evidence_sha256"] = digest(evidence);
        r["reason"] = "executed map_traces -> adapt_v1 -> solve/audit";
    } catch (const std::exception& ex) {
        r["reason"] = "未核: " + stage + ": " + ex.what();
    }
    return r;
}
std::string canonical(const J& x) {
    if (x.is_number()) {
        double v = x.as<double>();
        if (!std::isfinite(v))
            throw std::invalid_argument("nonfinite canonical number");
        if (v == 0)
            return "0";
        char buffer[64];
        auto result = std::to_chars(buffer, buffer + 64, v, std::chars_format::scientific);
        if (result.ec != std::errc{})
            throw std::invalid_argument("number encoding");
        std::string n(buffer, result.ptr);
        auto e = n.find_first_of("eE");
        if (e == std::string::npos)
            return n;
        int exponent = std::stoi(n.substr(e + 1));
        std::string mantissa = n.substr(0, e), sign;
        if (mantissa[0] == '-') {
            sign = "-";
            mantissa.erase(0, 1);
        }
        auto dot = mantissa.find('.');
        int decimal =
            dot == std::string::npos ? static_cast<int>(mantissa.size()) : static_cast<int>(dot);
        if (dot != std::string::npos)
            mantissa.erase(dot, 1);
        decimal += exponent;
        if (v < 0)
            v = -v;
        if (v >= 1e-6 && v < 1e21) {
            if (decimal <= 0)
                return sign + "0." + std::string(static_cast<std::size_t>(-decimal), '0') +
                       mantissa;
            if (decimal >= static_cast<int>(mantissa.size()))
                return sign + mantissa +
                       std::string(static_cast<std::size_t>(decimal) - mantissa.size(), '0');
            mantissa.insert(static_cast<std::size_t>(decimal), ".");
            return sign + mantissa;
        }
        return n.substr(0, e) + "e" + (exponent >= 0 ? "+" : "-") +
               std::to_string(std::abs(exponent));
    }
    if (x.is_array()) {
        std::string out = "[";
        bool first = true;
        for (const auto& a : x.array_range()) {
            if (!first)
                out += ",";
            first = false;
            out += canonical(a);
        }
        return out + "]";
    }
    if (x.is_object()) {
        std::vector<std::pair<std::u16string, std::string>> keys;
        for (const auto& a : x.object_range()) {
            std::u16string utf16;
            jsoncons::unicode_traits::convert(a.key().data(), a.key().size(), utf16);
            keys.emplace_back(std::move(utf16), std::string(a.key()));
        }
        std::sort(keys.begin(), keys.end());
        std::string out = "{";
        bool first = true;
        for (const auto& key : keys) {
            if (!first)
                out += ",";
            first = false;
            out += J(key.second).to_string() + ":" + canonical(x.at(key.second));
        }
        return out + "}";
    }
    return x.to_string();
}
std::string hash(const std::string& type, const J& payload) {
    J preimage = J::array();
    preimage.push_back(type);
    preimage.push_back("screen-c14n/1");
    preimage.push_back(payload);
    auto bytes = canonical(preimage);
    return chipcae::jobmgr::sha256_hex(bytes);
}
J model_input(const Request& q) {
    J m = J::object();
    m["id"] = q.model.id;
    m["outline_um"] = J::parse("[[0,0],[320,0],[320,240],[0,240]]");
    // Existing rectangular fixture, including all grid/layer/source inputs.
    m["x_m"] = q.grid.x; m["y_m"] = q.grid.y; m["z_m"] = q.grid.z;
    m["layers"] = J::array();
    for (const auto& l : q.model.layers) {
        J v = J::object(); v["name"] = l.name; v["material"] = l.material;
        v["thickness_m"] = l.thickness_m; m["layers"].push_back(v);
    }
    m["sources"] = J::array();
    for (const auto& s : q.sources) { J v = J::object(); v["lo"] = s.lo; v["hi"] = s.hi; v["watts"] = s.watts; m["sources"].push_back(v); }
    m["bottom_K"] = q.bottom_K; m["ambient_K"] = q.ambient_K; m["h"] = q.h;
    return m;
}
bool valid_model(const chipcae::material::screen_diag3::v1::RecheckRequest& r, const Request& q) {
    const auto& c = r.after_context;
    return c.at("model") == model_input(q) &&
           c.at("model_sha256").as<std::string>() == hash("model", model_input(q)) &&
           r.after_binding_sha256 == hash("recheck-binding", c);
}
J seal(const chipcae::material::screen_diag3::v1::RecheckRequest& request,
       const std::string& version,
       const J& output) {
    J e = J::object();
    e["input_binding_sha256"] = request.after_binding_sha256;
    e["upstream_result_sha256"] = request.upstream_result_sha256;
    e["version"] = version;
    e["output_sha256"] = digest(output);
    return e;
}
J recheck(const Request& q) {
    namespace leaf = chipcae::material::screen_diag3::v1;
    auto initial = produce(q, false);
    if (!initial.contains("pair"))
        return initial;
    J projection, recovered, pe, re;
    std::string failure;
    leaf::RecheckServices services;
    services.projection =
        [&](const leaf::RecheckRequest& request) -> std::optional<leaf::RecheckEvidence> {
        if (!valid_model(request, q) || request.stage != "projection")
            return {};
        auto out = produce(q, false);
        if (!out.contains("projection")) {
            failure = out.at("reason").as<std::string>();
            return {};
        }
        projection = out.at("projection");
        pe = seal(request, q.after_version, projection);
        return leaf::RecheckEvidence{"mesh.trace.map_traces+screen_layers.adapt_v1",
                                     request.after_binding_sha256,
                                     digest(pe),
                                     ""};
    };
    services.recovery =
        [&](const leaf::RecheckRequest& request) -> std::optional<leaf::RecheckEvidence> {
        if (!valid_model(request, q) || request.stage != "recovery" || request.upstream_result_sha256 != digest(pe))
            return {};
        auto out = produce(q, true);
        if (!out.contains("result")) {
            failure = out.at("reason").as<std::string>();
            return {};
        }
        if (out.at("projection") != projection) {
            failure = "未核: projection changed during recovery";
            return {};
        }
        recovered = out;
        re = seal(request, q.after_version, out.at("result"));
        return leaf::RecheckEvidence{"struct_thermal.solve+audit",
                                     request.after_binding_sha256,
                                     digest(re),
                                     digest(out.at("field"))};
    };
    auto pair = initial.at("pair");
    pair["model"] = model_input(q);
    auto r = leaf::evaluate(pair, {}, services);
    if (r.at("recovery_rechecked").as<bool>()) {
        r["projection"] = projection;
        r["field"] = recovered.at("field");
        r["result"] = recovered.at("result");
        r["projection_evidence"] = pe;
        r["recovery_evidence"] = re;
        r["evidence"] = recovered.at("evidence");
        r["evidence_sha256"] = digest(r.at("evidence"));
        r["reason"] = "executed map_traces -> adapt_v1 -> solve/audit";
    } else if (!failure.empty())
        r["reason"] = failure;
    r["pair"] = pair;
    return r;
}
J SourceSession::run(const std::string& source) {
    if (sealed_ && source == sealed_source_)
        return *sealed_;
    request_.after_source = source;
    ++service_calls_;
    auto result = recheck(request_);
    if (result.at("projection_rechecked").as<bool>() &&
        result.at("recovery_rechecked").as<bool>() && result.contains("evidence_sha256")) {
        sealed_ = result;
        sealed_source_ = source;
    }
    return result;
}
chipcae::material::screen_diag3::v1::RecheckServices services_for(const Request& q) {
    namespace leaf = chipcae::material::screen_diag3::v1;
    auto callback = [q](const leaf::RecheckRequest& req) -> std::optional<leaf::RecheckEvidence> {
        if (!valid_model(req, q)) return {};
        auto out = produce(q, req.stage == "recovery");
        const auto key = req.stage == "projection" ? "projection" : "result";
        if (!out.contains(key)) return {};
        auto e = seal(req, q.after_version, out.at(key));
        return leaf::RecheckEvidence{req.stage, req.after_binding_sha256, digest(e),
            req.stage == "recovery" ? digest(out.at("field")) : ""};
    };
    return {callback, callback};
}
} // namespace material_recheck
