#include "power_rules.hpp"

#include <algorithm>
#include <cmath>
#include <jsoncons/json.hpp>
#include <jsoncons/json_cursor.hpp>
#include <set>
#include <stdexcept>
namespace chipcae::screen {
namespace {
using J = jsoncons::json;
struct Invalid {
    std::string id, field, reason;
};
void require(bool b, const std::string& id, const std::string& p, const std::string& why) {
    if (!b)
        throw Invalid{id, p, why};
}
void keys(const J& j, std::initializer_list<const char*> names, const std::string& p) {
    require(j.is_object(), "case", p, "object required");
    std::set<std::string> allowed;
    for (auto n : names) {
        allowed.insert(n);
        require(j.contains(n), "case", p + "/" + n, "missing key");
    }
    for (const auto& kv : j.object_range())
        require(
            allowed.count(kv.key()) != 0, "case", p + "/" + std::string(kv.key()), "unknown key");
}
double number(const J& v, const std::string& id, const std::string& p) {
    require(v.is_number() && !v.is_bool(), id, p, "number required");
    // jsoncons stores out-of-range decimal and integer tokens as tagged strings;
    // as<double>() can silently turn those representations into zero.
    require(v.tag() != jsoncons::semantic_tag::bigdec, id, p, "finite number required");
    require(v.tag() != jsoncons::semantic_tag::bigint, id, p, "finite number required");
    double n = v.as<double>();
    require(std::isfinite(n), id, p, "finite number required");
    return n;
}
std::string ident(const J& v, const std::string& p) {
    require(v.is_string(), "case", p, "string required");
    auto s = v.as<std::string>();
    require(!s.empty(), s, p, "empty identity");
    return s;
}
void rect(const J& v, const J& parent, const std::string& id, const std::string& p, bool align) {
    require(v.is_array() && v.size() == 4, id, p, "rectangle required");
    for (std::size_t a = 0; a < 4; ++a) {
        double n = number(v[a], id, p);
        require(
            std::floor(n) == n && std::abs(n) <= 9007199254740991., id, p, "safe integer required");
        if (align)
            require(std::fmod(n, 80) == 0, id, p, "die alignment");
    }
    require(v[2].as<double>() > v[0].as<double>() && v[3].as<double>() > v[1].as<double>(),
            id,
            p,
            "positive area required");
    require(v[0].as<double>() >= parent[0].as<double>() &&
                v[1].as<double>() >= parent[1].as<double>() &&
                v[2].as<double>() <= parent[2].as<double>() &&
                v[3].as<double>() <= parent[3].as<double>(),
            id,
            p,
            "outside parent");
}
J validate(const J& c, double& total) {
    keys(c,
         {"schema", "footprint_um", "materials", "layers", "dies", "boundary", "metrics"},
         "/case");
    require(
        c["schema"] == J("chipcae.screen-case/1"), "case", "/case/schema", "unsupported schema");
    const auto& fp = c["footprint_um"];
    require(fp.is_array() && fp.size() == 2, "case", "/case/footprint_um", "dimensions required");
    for (const auto& v : fp.array_range()) {
        double n = number(v, "case", "/case/footprint_um");
        require(n >= 160 && n <= 1600 && std::fmod(n, 80) == 0,
                "case",
                "/case/footprint_um",
                "invalid footprint");
    }
    J domain = J::array({0, 0, fp[0], fp[1]});
    std::set<std::string> mats, layers, dies;
    require(c["materials"].is_array(), "case", "/case/materials", "array required");
    for (const auto& m : c["materials"].array_range()) {
        keys(m, {"material_id", "k_W_mK"}, "/case/materials");
        auto id = ident(m["material_id"], "/case/materials");
        require(mats.insert(id).second && number(m["k_W_mK"], id, "/case/materials/k_W_mK") > 0,
                id,
                "/case/materials",
                "invalid material");
    }
    require(c["layers"].is_array() && c["layers"].size() >= 2 && c["layers"].size() <= 10,
            "case",
            "/case/layers",
            "invalid layers");
    for (const auto& l : c["layers"].array_range()) {
        keys(l, {"layer_id", "thickness_um", "material_id"}, "/case/layers");
        auto id = ident(l["layer_id"], "/case/layers");
        double t = number(l["thickness_um"], id, "/case/layers/thickness_um");
        require(layers.insert(id).second && (t == 40 || t == 80) &&
                    mats.count(ident(l["material_id"], "/case/layers/material_id")),
                id,
                "/case/layers",
                "invalid layer reference or thickness");
    }
    keys(c["boundary"],
         {"ambient_C", "bottom_C", "top_W_m2K", "stress_free_C", "sides", "contact"},
         "/case/boundary");
    const auto& bc = c["boundary"];
    for (auto name : {"ambient_C", "bottom_C", "stress_free_C"})
        require(number(bc[name], "boundary", std::string("/case/boundary/") + name) >= -273.15,
                "boundary",
                "/case/boundary",
                "invalid absolute temperature");
    require(bc["bottom_C"] == bc["ambient_C"] &&
                number(bc["top_W_m2K"], "boundary", "/case/boundary/top_W_m2K") > 0 &&
                bc["sides"] == J("adiabatic") && bc["contact"] == J("none"),
            "boundary",
            "/case/boundary",
            "unsupported boundary");
    require(c["metrics"].is_array() && !c["metrics"].empty(),
            "case",
            "/case/metrics",
            "metrics required");
    std::set<std::string> metrics;
    for (const auto& metric : c["metrics"].array_range()) {
        auto name = ident(metric, "/case/metrics");
        require((name == "die_peak" || name == "hotspot" || name == "ranking") &&
                    metrics.insert(name).second,
                "case",
                "/case/metrics",
                "unsupported or duplicate metric");
    }
    const auto& ds = c["dies"];
    require(ds.is_array() && ds.size() > 0 && ds.size() <= 16,
            "case",
            "/case/dies",
            "1 to 16 dies required");
    J rows = J::array();
    total = 0;
    std::size_t spotcount = 0;
    for (const auto& d : ds.array_range()) {
        keys(d,
             {"die_id", "display_name", "layer_id", "material_id", "rect_um", "power_W", "spots"},
             "/case/dies");
        auto id = ident(d["die_id"], "/case/dies/die_id");
        std::string p = "/case/dies/" + id;
        require(dies.insert(id).second && layers.count(ident(d["layer_id"], p + "/layer_id")) &&
                    mats.count(ident(d["material_id"], p + "/material_id")),
                id,
                p,
                "duplicate identity or missing reference");
        require(d["display_name"].is_string(), id, p + "/display_name", "string required");
        rect(d["rect_um"], domain, id, p + "/rect_um", true);
        for (const auto& other : ds.array_range()) {
            if (&other == &d)
                break;
            if (other["layer_id"] == d["layer_id"]) {
                const auto& a = other["rect_um"];
                const auto& b = d["rect_um"];
                require(!(a[0].as<double>() < b[2].as<double>() &&
                          b[0].as<double>() < a[2].as<double>() &&
                          a[1].as<double>() < b[3].as<double>() &&
                          b[1].as<double>() < a[3].as<double>()),
                        id,
                        p + "/rect_um",
                        "overlapping dies");
            }
        }
        double power = number(d["power_W"], id, p + "/power_W");
        require(!std::signbit(power), id, p + "/power_W", "negative power");
        total += power;
        require(d["spots"].is_array(), id, p + "/spots", "array required");
        J spots = J::array();
        double sum = 0;
        std::set<std::string> ids;
        for (const auto& s : d["spots"].array_range()) {
            keys(s, {"spot_id", "rect_um", "power_W"}, p + "/spots");
            auto sid = ident(s["spot_id"], p + "/spots");
            require(ids.insert(sid).second, sid, p + "/spots", "duplicate identity");
            rect(s["rect_um"], d["rect_um"], sid, p + "/spots/rect_um", false);
            double w = number(s["power_W"], sid, p + "/spots/power_W");
            require(w > 0, sid, p + "/spots/power_W", "positive spot power required");
            sum += w;
            ++spotcount;
            J row;
            row["spot_id"] = sid;
            row["power_W"] = w;
            spots.push_back(row);
        }
        double b = power - sum;
        std::string related = id;
        for (const auto& sid : ids)
            related += " " + sid;
        require(std::isfinite(sum) && b >= -1e-12 * power,
                related,
                p + "/spots",
                "spot power exceeds die power");
        if (std::abs(b) <= 1e-12 * power)
            b = 0;
        std::sort(
            spots.array_range().begin(), spots.array_range().end(), [](const J& a, const J& b) {
                return a["spot_id"].as<std::string>() < b["spot_id"].as<std::string>();
            });
        J row;
        row["die_id"] = id;
        row["power_W"] = power;
        row["background_W"] = b;
        row["spots"] = spots;
        rows.push_back(row);
    }
    require(spotcount <= 24 && std::isfinite(total) && total >= 0,
            "case",
            "/case/dies",
            "invalid package power or spot count");
    std::sort(rows.array_range().begin(), rows.array_range().end(), [](const J& a, const J& b) {
        return a["die_id"].as<std::string>() < b["die_id"].as<std::string>();
    });
    return rows;
}
J& die(J& c, const J& id) {
    for (auto& d : c["dies"].array_range())
        if (d["die_id"] == id)
            return d;
    throw Invalid{id.as<std::string>(), "/edit/die_id", "missing die"};
}
void set(J& d, double w, const J& distribution) {
    auto id = d["die_id"].as<std::string>();
    double old = d["power_W"].as<double>();
    require(std::isfinite(w) && !std::signbit(w), id, "/edit/power_W", "invalid power");
    if (w == 0) {
        require(distribution == J("clear"), id, "/edit/distribution", "clear required");
        d["spots"] = J::array();
    } else if (old > 0) {
        require(distribution == J("scale"), id, "/edit/distribution", "scale required");
        for (auto& s : d["spots"].array_range())
            s["power_W"] = s["power_W"].as<double>() * (w / old);
    } else if (distribution == J("uniform"))
        d["spots"] = J::array();
    else {
        require(
            distribution.is_array(), id, "/edit/distribution", "explicit distribution required");
        d["spots"] = distribution;
    }
    d["power_W"] = w;
}
void move_spot(J& c, const J& e) {
    J candidate = c;
    auto& d = die(candidate, e["die_id"]);
    const auto& delta = e["delta_um"];
    require(delta.is_array() && delta.size() == 2,
            "edit",
            "/edit/delta_um",
            "two integer offsets required");
    bool found = false;
    for (auto& s : d["spots"].array_range())
        if (s["spot_id"] == e["spot_id"]) {
            found = true;
            for (std::size_t a = 0; a < 2; ++a) {
                double v = number(delta[a], "edit", "/edit/delta_um");
                require(std::floor(v) == v, "edit", "/edit/delta_um", "integer required");
                s["rect_um"][a] = s["rect_um"][a].as<double>() + v;
                s["rect_um"][a + 2] = s["rect_um"][a + 2].as<double>() + v;
            }
        }
    require(found, "edit", "/edit/spot_id", "missing spot");
    double total = 0;
    validate(candidate, total);
    c.swap(candidate);
}
void inspect_event(std::vector<std::set<std::string>>& objects, const jsoncons::staj_event& event) {
    if (event.event_type() == jsoncons::staj_event_type::begin_object)
        objects.emplace_back();
    else if (event.event_type() == jsoncons::staj_event_type::end_object)
        objects.pop_back();
    else if (event.event_type() == jsoncons::staj_event_type::key) {
        auto key = event.get<std::string>();
        require(!objects.empty(), "request", "/" + key, "key outside object");
        require(objects.back().insert(key).second, "request", "/" + key, "duplicate key");
    }
}
} // namespace
std::string power_rules_v1(std::string_view request) {
    J out;
    out["schema"] = "screen-power/1";
    out["checker_lock_sha256"] = "";
    out["ok"] = false;
    out["case"] = J::null();
    out["rows"] = J::null();
    out["total_W"] = J::null();
    out["errors"] = J::array();
    try {
        // Inspect the event stream before DOM parsing can collapse duplicate keys.
        std::vector<std::set<std::string>> objects;
        jsoncons::json_string_cursor cursor(request);
        for (; !cursor.done(); cursor.next()) {
            const auto& event = cursor.current();
            inspect_event(objects, event);
        }
        J in = J::parse(request);
        keys(in, {"schema", "checker_lock_sha256", "case", "edit"}, "/");
        out["checker_lock_sha256"] = in["checker_lock_sha256"];
        require(in["schema"] == J("screen-power/1"), "request", "/schema", "unsupported schema");
        require(in["checker_lock_sha256"] ==
                    J("a1f6495a5c1ad82958959a2f1c665573ea34f5655435116532a2e0baefe73769"),
                "request",
                "/checker_lock_sha256",
                "lock mismatch");
        J c = in["case"];
        double total = 0;
        validate(c, total);
        const auto& e = in["edit"];
        require(e.is_object(), "edit", "/edit", "object required");
        require(e.contains("op"), "edit", "/edit/op", "missing key");
        auto op = ident(e.at("op"), "/edit/op");
        if (op == "validate")
            keys(e, {"op"}, "/edit");
        else if (op == "set") {
            keys(e, {"op", "die_id", "power_W", "distribution"}, "/edit");
            set(die(c, e["die_id"]),
                number(e["power_W"], "edit", "/edit/power_W"),
                e["distribution"]);
        } else if (op == "move") {
            keys(e, {"op", "die_id", "spot_id", "delta_um"}, "/edit");
            move_spot(c, e);
        } else if (op == "transfer") {
            keys(
                e, {"op", "from_die_id", "to_die_id", "power_W", "receiver_distribution"}, "/edit");
            require(e["from_die_id"] != e["to_die_id"], "edit", "/edit", "different dies required");
            auto& from = die(c, e["from_die_id"]);
            auto& to = die(c, e["to_die_id"]);
            double w = number(e["power_W"], "edit", "/edit/power_W"),
                   p = from["power_W"].as<double>();
            require(w > 0 && w <= p, "edit", "/edit/power_W", "invalid transfer");
            set(from, p - w, J(p == w ? "clear" : "scale"));
            set(to, to["power_W"].as<double>() + w, e["receiver_distribution"]);
        } else
            throw Invalid{"edit", "/edit/op", "unsupported operation"};
        auto rows = validate(c, total);
        out["ok"] = true;
        out["case"] = c;
        out["rows"] = rows;
        out["total_W"] = total;
    } catch (const Invalid& e) {
        J err;
        err["code"] = "INPUT_INVALID";
        err["affected_object"]["type"] = "input";
        err["affected_object"]["id"] = e.id;
        err["field"] = e.field;
        err["reason"] = e.reason;
        err["next_action"] = "correct input";
        err["scope"] = "request";
        out["errors"].push_back(err);
    } catch (const std::exception& e) {
        J err;
        err["code"] = "INPUT_INVALID";
        err["affected_object"]["type"] = "input";
        err["affected_object"]["id"] = J::null();
        err["field"] = "/";
        err["reason"] = e.what();
        err["next_action"] = "correct input";
        err["scope"] = "request";
        out["errors"].push_back(err);
    }
    return out.to_string();
}
} // namespace chipcae::screen
