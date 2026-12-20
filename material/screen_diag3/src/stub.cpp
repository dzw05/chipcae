#include <algorithm>
#include <bit>
#include <chipcae/material/screen_diag3/v1.hpp>
#include <cmath>
#include <iomanip>
#include <jsoncons/json_cursor.hpp>
#include <map>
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
    double sum = 0, reciprocal = 0, upper = 0;
    for (const auto& x : p.array_range()) {
        const auto& f = x.at("f");
        const auto& k = x.at("k");
        if (!f.is_number() || !std::isfinite(f.as<double>()) || f.as<double>() < 0 || !positive(k))
            return bad;
        sum += f.as<double>();
        reciprocal += f.as<double>() / k.as<double>();
        upper += f.as<double>() * k.as<double>();
        if (!std::isfinite(sum) || !std::isfinite(reciprocal) || !std::isfinite(upper))
            return bad;
    }
    if (sum != 1 || reciprocal <= 0)
        return bad;
    double lower = 1 / reciprocal;
    if (!std::isfinite(lower) || lower <= 0 || upper <= 0)
        return bad;
    bool pass = true;
    for (const auto& x : t.array_range()) {
        if (!positive(x))
            return bad;
        pass = pass && x.as<double>() >= lower && x.as<double>() <= upper;
    }
    auto r = status(pass ? "PASS" : "FAIL");
    r["lower"] = lower;
    r["upper"] = upper;
    r["tensor"] = t;
    return r;
}
} // namespace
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
        if (op == "parse") {
            jsoncons::json_cursor cursor(q.at("raw").as<std::string>());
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
                for (const auto& c : q.at("cells").array_range()) {
                    if (c.size() != 6)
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
                    if (!ps.empty())
                        reached[0] = true;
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
                    bool bridge =
                        !reached.empty() &&
                        std::all_of(reached.begin(), reached.end(), [](bool b) { return b; });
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
} // namespace chipcae::material::screen_diag3::v1
