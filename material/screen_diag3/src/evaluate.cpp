#include "sha256_stream.hpp"

#include <Kokkos_Core.hpp>
#include <algorithm>
#include <bit>
#include <charconv>
#include <chipcae/material/screen_diag3/v1.hpp>
#include <cmath>
#include <iomanip>
#include <jsoncons/json_cursor.hpp>
#include <jsoncons/utility/unicode_traits.hpp>
#include <map>
#include <memory>
#include <set>
#include <sstream>

namespace chipcae::material::screen_diag3::v1 {
namespace {
using J = jsoncons::json;
J status(const char* s) {
    J r = J::object();
    r["status"] = s;
    r["eligible"] = false;
    return r;
}
bool positive(const J& x) {
    return x.is_number() && std::isfinite(x.as<double>()) && x.as<double>() > 0;
}
bool digest(const J& x) {
    if (!x.is_string())
        return false;
    auto s = x.as<std::string>();
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}
// RFC 8785 number spelling: shortest round trip with ECMAScript decimal cutoffs.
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
    chipcae::jobmgr::detail::Sha256 digest;
    digest.update(bytes);
    return digest.hex_final();
}
J bindings(const J& input) {
    J r = J::object(), payload = J::object();
    payload["case"] = input;
    payload["files"] = J::array();
    r["input_hash"] = hash("input", payload);
    J physics = input;
    physics.erase("material_evidence");
    physics.erase("metrics");
    r["physics_hash"] = hash("physics", physics);
    J context = J::object();
    context["input_hash"] = r.at("input_hash");
    context["physics_hash"] = r.at("physics_hash");
    J preview = J::object();
    preview["context"] = context;
    preview["selection"] = J::object();
    preview["planned_cells"] = 1;
    r["preview_sha256"] = hash("preview", preview);
    J command = context;
    command["op"] = "submit";
    command["preview_sha256"] = r.at("preview_sha256");
    r["command_hash"] = hash("command", command);
    J definition = J::object();
    definition["case"] = input;
    definition["physics_hash"] = r.at("physics_hash");
    r["model_hash"] = hash("model", definition);
    return r;
}
J validate(const J& q) {
    auto bad = status("INPUT_INVALID");
    bool tensor = q.contains("tensor"), scalar = q.contains("k_W_mK");
    if (tensor == scalar)
        return bad;
    if (scalar && !positive(q.at("k_W_mK")))
        return bad;
    if (tensor) {
        const auto& t = q.at("tensor");
        auto kind = t.at("kind").as<std::string>();
        if (kind == "inplane2_kz")
            return status("UNSUPPORTED");
        if (kind != "scalar" && kind != "diag3")
            return bad;
        const auto& a = t.at("values_W_mK");
        if (!a.is_array() || a.size() != (kind == "scalar" ? 1u : 3u))
            return bad;
        for (const auto& x : a.array_range())
            if (!positive(x))
                return bad;
        if (!q.contains("layers") || !q.at("layers").is_array() || q.at("layers").empty())
            return bad;
    }
    if (q.contains("volume") &&
        (!q.at("volume").is_number() || !std::isfinite(q.at("volume").as<double>()) ||
         q.at("volume").as<double>() < 0))
        return bad;
    if (q.contains("block_ids")) {
        double prev = 0;
        for (const auto& id : q.at("block_ids").array_range()) {
            if (!positive(id))
                return bad;
            double n = id.as<double>();
            if (n != std::floor(n) || n > 9007199254740991.0 || n <= prev)
                return bad;
            prev = n;
        }
    }
    J r = status("PASS");
    r["material_evidence"] = J::null();
    if (!q.contains("material_evidence"))
        return tensor ? bad : r;
    const auto& e = q.at("material_evidence");
    if (!e.is_object() || !e.at("applicability").is_string() ||
        e.at("applicability").as<std::string>().empty() || !e.at("risks").is_array())
        return bad;
    for (const char* name : {"layout", "equivalent", "projection", "recovery"}) {
        const auto& item = e.at(name);
        if (item.is_null()) {
            if (std::string(name) != "layout" || e.at("risks").empty())
                return bad;
            continue;
        }
        if (!item.is_object())
            return bad;
        for (const char* f : {"version", "source"})
            if (!item.at(f).is_string() || item.at(f).as<std::string>().empty())
                return bad;
        if (!digest(item.at("sha256")) || !item.at("depends_on").is_array())
            return bad;
        for (const auto& d : item.at("depends_on").array_range())
            if (!digest(d))
                return bad;
    }
    r["material_evidence"] = e;
    r["risks"] = e.at("risks");
    return r;
}
J wiener(const J& q) {
    const auto& p = q.at("phases");
    const auto& t = q.at("tensor");
    auto bad = status("INPUT_INVALID");
    if (!p.is_array() || p.empty() || !t.is_array() || t.size() != 3)
        return bad;
    long double sum = 0, reciprocal = 0, upper = 0;
    for (const auto& x : p.array_range()) {
        const auto& f = x.at("f");
        const auto& k = x.at("k");
        if (!f.is_number() || !std::isfinite(f.as<double>()) || f.as<double>() < 0 || !positive(k))
            return bad;
        sum += f.as<double>();
        reciprocal += static_cast<long double>(f.as<double>()) / k.as<double>();
        upper += static_cast<long double>(f.as<double>()) * k.as<double>();
        if (!std::isfinite(sum) || !std::isfinite(reciprocal) || !std::isfinite(upper))
            return bad;
    }
    if (sum != 1 || reciprocal <= 0)
        return bad;
    double lower = static_cast<double>(1 / reciprocal);
    double upper64 = static_cast<double>(upper);
    if (!std::isfinite(lower) || lower <= 0 || !std::isfinite(upper64) || upper64 <= 0 ||
        reciprocal > std::numeric_limits<double>::max())
        return bad;
    bool pass = true;
    for (const auto& x : t.array_range()) {
        if (!positive(x))
            return bad;
        pass = pass && x.as<double>() >= lower && x.as<double>() <= upper64;
    }
    std::array<double, 3> components{t[0].as<double>(), t[1].as<double>(), t[2].as<double>()};
    auto device_result =
        check_tensors(std::span<const std::array<double, 3>>(&components, 1), lower, upper64);
    pass = pass && device_result[0] != 0;
    auto r = status(pass ? "PASS" : "FAIL");
    r["lower"] = lower;
    r["upper"] = upper64;
    r["tensor"] = t;
    return r;
}
} // namespace
std::vector<unsigned char>
check_tensors(std::span<const std::array<double, 3>> tensors, double lower, double upper) {
    if (!Kokkos::is_initialized())
        throw std::runtime_error("Kokkos initialization required");
    Kokkos::View<double* [3]> values("screen_diag3_tensors", tensors.size());
    Kokkos::View<unsigned char*> result("screen_diag3_results", tensors.size());
    auto host = Kokkos::create_mirror_view(values);
    for (std::size_t i = 0; i < tensors.size(); ++i)
        for (std::size_t a = 0; a < 3; ++a)
            host(i, a) = tensors[i][a];
    Kokkos::deep_copy(values, host);
    Kokkos::parallel_for(
        "screen_diag3_wiener",
        Kokkos::RangePolicy<Kokkos::DefaultExecutionSpace, Kokkos::IndexType<std::size_t>>(
            0, tensors.size()),
        KOKKOS_LAMBDA(std::size_t i) {
            bool valid = true;
            for (int a = 0; a < 3; ++a)
                valid = valid && values(i, a) >= lower && values(i, a) <= upper && values(i, a) > 0;
            result(i) = static_cast<unsigned char>(valid);
        });
    auto output = Kokkos::create_mirror_view_and_copy(Kokkos::HostSpace{}, result);
    std::vector<unsigned char> out(tensors.size());
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = output(i);
    return out;
}
jsoncons::json evaluate(const J& q, std::span<const MaterialParams> materials) {
    try {
        auto op = q.at("op").as<std::string>();
        if (op == "validate")
            return validate(q);
        if (op == "wiener")
            return wiener(q);
        if (op == "resolve") {
            std::map<std::string, double> found;
            for (const auto& m : materials) {
                if (!m.conductivity || !std::isfinite(*m.conductivity) || *m.conductivity <= 0 ||
                    !found.emplace(m.id, *m.conductivity).second)
                    return status("INPUT_INVALID");
            }
            std::set<std::string> ids;
            for (const auto& id : q.at("ids").array_range())
                if (!ids.insert(id.as<std::string>()).second ||
                    !found.contains(id.as<std::string>()))
                    return status("INPUT_INVALID");
            auto r = status("PASS");
            r["resolved"] = J::array();
            for (const auto& id : ids) {
                J m = J::object();
                m["id"] = id;
                m["conductivity"] = found.at(id);
                r["resolved"].push_back(m);
            }
            return r;
        }
        if (op == "direction") {
            auto r = status("UNVERIFIED");
            r["reason"] = "方向性未表达、需局部精算或升级";
            r["directional_verified"] = false;
            return r;
        }
        if (op == "volume_difference") {
            double ref = q.at("reference").as<double>(), d = q.at("difference").as<double>();
            if (!std::isfinite(ref) || !std::isfinite(d) || ref < 0)
                return status("INPUT_INVALID");
            auto r = status((ref == 0 ? d == 0 : std::abs(d) / ref <= 1e-12) ? "PASS" : "FAIL");
            r["difference"] = d;
            return r;
        }
        if (op == "preserve_geometry") {
            auto r = status("PASS");
            r["cells"] = q.at("cells");
            return r;
        }
        if (op == "canonical") {
            auto r = status("PASS");
            r["canonical"] = canonical(q.at("value"));
            return r;
        }
        if (op == "roundtrip") {
            auto bits = std::bit_cast<std::uint64_t>(q.at("value").as<double>());
            std::ostringstream s;
            s << std::hex << std::setfill('0') << std::setw(16) << bits;
            auto r = status("PASS");
            r["bits"] = s.str();
            return r;
        }
        if (op == "equivalence") {
            auto r = status("UNVERIFIED");
            r["missing"] = J::array();
            r["missing"].push_back(q.at("missing"));
            r["owner"] = "Zhiwei";
            return r;
        }
        if (op == "dispatch") {
            auto r = status("UNSUPPORTED");
            r["dispatched"] = false;
            return r;
        }
        if (op == "provenance_pair") {
            const auto& before = q.at("before");
            if (validate(before).at("status").as<std::string>() != "PASS")
                return status("INPUT_INVALID");
            J after = before;
            after["material_evidence"]["equivalent"]["source"] = q.at("after_source");
            if (validate(after).at("status").as<std::string>() != "PASS")
                return status("INPUT_INVALID");
            auto a = bindings(before), b = bindings(after), r = status("PASS");
            r["before"] = a;
            r["after"] = b;
            r["changed"] = J::array();
            r["unchanged"] = J::array();
            for (const char* field :
                 {"input_hash", "preview_sha256", "command_hash", "model_hash", "physics_hash"}) {
                r[a.at(field) == b.at(field) ? "unchanged" : "changed"].push_back(field);
            }
            bool changed = before.at("material_evidence") != after.at("material_evidence");
            r["projection_invalidated"] = changed;
            r["recovery_invalidated"] = changed;
            r["projection_rechecked"] = false;
            r["recovery_rechecked"] = false;
            r["old_dependency_reusable"] = !changed;
            return r;
        }
        if (op == "parse") {
            auto raw = q.at("raw").as<std::string>();
            jsoncons::json_string_cursor cursor(raw);
            std::vector<std::set<std::string>> objects;
            for (; !cursor.done(); cursor.next()) {
                auto type = cursor.current().event_type();
                if (type == jsoncons::staj_event_type::begin_object)
                    objects.emplace_back();
                else if (type == jsoncons::staj_event_type::end_object)
                    objects.pop_back();
                else if (type == jsoncons::staj_event_type::key &&
                         !objects.back().insert(cursor.current().get<std::string>()).second)
                    return status("INPUT_INVALID");
            }
            auto parsed = J::parse(q.at("raw").as<std::string>());
            return validate(parsed);
        }
        if (op == "mapping") {
            auto r = status("UNVERIFIED");
            r["mapping"] = "UNVERIFIED";
            r["equivalent"] = "UNVERIFIED";
            r["line_modification_verified"] = false;
            if (q.contains("contributions")) {
                std::set<std::string> seen;
                for (const auto& c : q.at("contributions").array_range())
                    if (!seen.insert(c.as<std::string>()).second) {
                        r["status"] = "FAIL";
                        r["duplicate_conductivity"] = true;
                        return r;
                    }
            }
            // An explicit reported topology violation cannot be accepted as a valid map.
            if (q.contains("fault")) {
                r["status"] = "FAIL";
                r["reason"] = q.at("fault");
                return r;
            }
            J reference = J::array();
            if (q.contains("prisms") && q.contains("cells")) {
                const auto& prisms = q.at("prisms");
                for (std::size_t i = 0; i < prisms.size(); ++i) {
                    const auto& p = prisms[i];
                    if (p.size() != 6)
                        return status("INPUT_INVALID");
                    for (std::size_t a = 0; a < 3; ++a)
                        if (!std::isfinite(p[a].as<double>()) ||
                            !std::isfinite(p[a + 3].as<double>()) ||
                            p[a + 3].as<double>() <= p[a].as<double>())
                            return status("INPUT_INVALID");
                    for (std::size_t j = 0; j < i; ++j) {
                        bool overlap = true;
                        for (std::size_t a = 0; a < 3; ++a)
                            overlap =
                                overlap &&
                                std::min(p[a + 3].as<double>(), prisms[j][a + 3].as<double>()) >
                                    std::max(p[a].as<double>(), prisms[j][a].as<double>());
                        if (overlap)
                            return status("INPUT_INVALID");
                    }
                }
                for (const auto& c : q.at("cells").array_range()) {
                    if (c.size() != 6)
                        return status("INPUT_INVALID");
                    // Validate cells even when there are no copper prisms.
                    for (std::size_t a = 0; a < 3; ++a)
                        if (!std::isfinite(c[a].as<double>()) ||
                            !std::isfinite(c[a + 3].as<double>()) ||
                            c[a + 3].as<double>() < c[a].as<double>())
                            return status("INPUT_INVALID");
                    double total = 0;
                    for (const auto& p : q.at("prisms").array_range()) {
                        if (p.size() != 6)
                            return status("INPUT_INVALID");
                        double v = 1;
                        for (std::size_t a = 0; a < 3; ++a) {
                            double lo = p.at(a).as<double>(), hi = p.at(a + 3).as<double>();
                            double cl = c.at(a).as<double>(), ch = c.at(a + 3).as<double>();
                            if (!std::isfinite(lo) || !std::isfinite(hi) || !std::isfinite(cl) ||
                                !std::isfinite(ch) || hi < lo || ch < cl)
                                return status("INPUT_INVALID");
                            v *= std::max(0.0, std::min(hi, ch) - std::max(lo, cl));
                        }
                        total += v;
                        if (!std::isfinite(total))
                            return status("INPUT_INVALID");
                    }
                    reference.push_back(total);
                }
                r["copper_volumes"] = reference;
                if (q.contains("claimed_bridge")) {
                    // Connectivity requires positive cross-section contacts. Point and edge
                    // contacts do not prove a conducting bridge.
                    const auto& ps = q.at("prisms");
                    std::vector<bool> reached(ps.size(), false);
                    auto contact = [](const J& a, const J& b) {
                        if (a.size() != 6 || b.size() != 6)
                            return false;
                        int positive = 0;
                        for (std::size_t axis = 0; axis < 3; ++axis) {
                            double lo = b[axis].as<double>(), hi = b[axis + 3].as<double>();
                            if (!std::isfinite(lo) || !std::isfinite(hi) || hi < lo)
                                return false;
                            double width = std::min(a[axis + 3].as<double>(), hi) -
                                           std::max(a[axis].as<double>(), lo);
                            if (width < 0)
                                return false;
                            positive += width > 0;
                        }
                        return positive >= 2;
                    };
                    bool endpoints = q.contains("endpoints") && q.at("endpoints").size() == 2;
                    for (std::size_t i = 0; endpoints && i < ps.size(); ++i)
                        reached[i] = contact(ps[i], q.at("endpoints")[0]);
                    for (std::size_t iteration = 0; iteration < ps.size(); ++iteration)
                        for (std::size_t i = 0; i < ps.size(); ++i)
                            for (std::size_t j = 0; j < ps.size(); ++j) {
                                if (!reached[i])
                                    continue;
                                int positive_axes = 0;
                                bool contact = true;
                                for (std::size_t a = 0; a < 3; ++a) {
                                    double overlap =
                                        std::min(ps[i][a + 3].as<double>(),
                                                 ps[j][a + 3].as<double>()) -
                                        std::max(ps[i][a].as<double>(), ps[j][a].as<double>());
                                    contact = contact && overlap >= 0;
                                    positive_axes += overlap > 0;
                                }
                                if (contact && positive_axes >= 2)
                                    reached[j] = true;
                            }
                    bool bridge = false;
                    for (std::size_t i = 0; endpoints && i < ps.size(); ++i)
                        bridge = bridge || (reached[i] && contact(ps[i], q.at("endpoints")[1]));
                    r["bridge"] = bridge;
                    r["status"] = bridge ? "UNVERIFIED" : "FAIL";
                }
            } else if (q.contains("reference"))
                reference = q.at("reference");
            if (q.contains("projected")) {
                const auto& projected = q.at("projected");
                if (reference.size() != projected.size() || reference.empty())
                    return status("INPUT_INVALID");
                bool pass = true;
                for (std::size_t i = 0; i < reference.size(); ++i) {
                    double ref = reference[i].as<double>(), v = projected[i].as<double>();
                    if (!std::isfinite(ref) || !std::isfinite(v) || ref < 0 || v < 0)
                        return status("INPUT_INVALID");
                    pass = pass && (ref == 0 ? v == 0 : std::abs(v - ref) / ref <= 1e-12);
                }
                r["mapping"] = pass ? "PASS" : "FAIL";
                if (!pass)
                    r["status"] = "FAIL";
            }
            return r;
        }
        return status("UNSUPPORTED");
    } catch (const std::exception& e) {
        auto r = status("INPUT_INVALID");
        r["reason"] = e.what();
        return r;
    }
}
jsoncons::json
evaluate(const J& q, std::span<const MaterialParams> materials, const RecheckServices& services) {
    auto r = evaluate(q, materials);
    if (r.at("status").as<std::string>() != "PASS" ||
        q.at("op").as<std::string>() != "provenance_pair")
        return r;
    try {
        auto require = [](bool ok, const char* why) {
            if (!ok)
                throw std::invalid_argument(why);
        };
        require(bool(services.projection) && bool(services.recovery), "missing recheck service");
        J after = q.at("before");
        after["material_evidence"]["equivalent"]["source"] = q.at("after_source");
        J context = J::object();
        context["input"] = after;
        context["bindings"] = r.at("after");
        require(q.contains("model"), "missing recheck model");
        context["model"] = q.at("model");
        context["model_sha256"] = hash("model", q.at("model"));
        auto binding = hash("recheck-binding", context);
        RecheckRequest request{"projection", context, binding, ""};
        auto projection = services.projection(request);
        auto check = [&](const std::optional<RecheckEvidence>& evidence, const char* stage) {
            require(evidence.has_value(), "producer returned no evidence");
            require(!evidence->producer.empty(), "missing producer");
            require(evidence->input_binding_sha256 == binding, "stale input binding");
            require(digest(J(evidence->result_sha256)), "invalid result digest");
            if (r.at("projection_invalidated").as<bool>())
                require(evidence->result_sha256 != q.at("before")
                                                       .at("material_evidence")
                                                       .at(stage)
                                                       .at("sha256")
                                                       .as<std::string>(),
                        "old dependency reused");
        };
        check(projection, "projection");
        require(projection->field_sha256.empty(), "projection returned field digest");
        request.stage = "recovery";
        request.upstream_result_sha256 = projection->result_sha256;
        auto recovery = services.recovery(request);
        check(recovery, "recovery");
        require(digest(J(recovery->field_sha256)), "missing recovery field digest");
        r["projection_rechecked"] = true;
        r["recovery_rechecked"] = true;
        r["recheck_evidence"] = J::object();
        for (const auto& item :
             {std::pair{"projection", *projection}, std::pair{"recovery", *recovery}}) {
            J e = J::object();
            e["producer"] = item.second.producer;
            e["input_binding_sha256"] = item.second.input_binding_sha256;
            e["result_sha256"] = item.second.result_sha256;
            e["field_sha256"] = item.second.field_sha256;
            r["recheck_evidence"][item.first] = e;
        }
        r["after_context"] = context;
    } catch (const std::exception& e) {
        r["reason"] = std::string("未核: ") + e.what();
    }
    return r;
}
} // namespace chipcae::material::screen_diag3::v1
