#include <chipcae/screen_sources/v1.hpp>
#include <cmath>
#include <set>
namespace chipcae::screen_sources::v1 {
static std::string validate(const Object& c) {
    if (!c.contains("schema") || c.at("schema") != "chipcae.screen-case/1")
        return "/schema";
    if (c.contains("loads"))
        return "/loads";
    for (auto f : {"dies", "materials", "layers"})
        if (!c.contains(f) || !c.at(f).is_array() || c.at(f).empty())
            return std::string("/") + f;
    if (!c.contains("metrics") || !c.at("metrics").is_array())
        return "/metrics";
    for (const auto& m : c.at("metrics").array_range())
        if (m != "die_peak" && m != "hotspot")
            return "/metrics";
    if (!c.contains("boundary"))
        return "/boundary";
    for (auto f : {"ambient_C", "bottom_C", "stress_free_C", "top_W_m2K"})
        if (!c.at("boundary").contains(f) || !c.at("boundary").at(f).is_number() ||
            !std::isfinite(c.at("boundary").at(f).as<double>()))
            return std::string("/boundary/") + f;
    std::set<std::string> materials, layers, ids, spots;
    for (const auto& m : c.at("materials").array_range())
        if (!materials.insert(m.at("material_id").as<std::string>()).second)
            return "/materials";
    for (const auto& l : c.at("layers").array_range())
        if (!layers.insert(l.at("layer_id").as<std::string>()).second ||
            !materials.contains(l.at("material_id").as<std::string>()) ||
            l.at("thickness_um").as<double>() <= 0)
            return "/layers";
    double total = 0;
    std::size_t i = 0;
    for (const auto& d : c.at("dies").array_range()) {
        auto prefix = "/dies/" + std::to_string(i++);
        if (!ids.insert(d.at("die_id").as<std::string>()).second)
            return prefix + "/die_id";
        for (auto f : {"layer_id", "material_id"})
            if (!d.contains(f) || !(std::string(f) == "layer_id" ? layers : materials)
                                       .contains(d.at(f).as<std::string>()))
                return prefix + "/" + f;
        auto rectangle = [](const Object& a) {
            if (!a.is_array() || a.size() != 4)
                return false;
            for (const auto& n : a.array_range())
                if (!n.is_number() || !std::isfinite(n.as<double>()) ||
                    std::abs(n.as<double>()) >= 9007199254740992.0 ||
                    std::trunc(n.as<double>()) != n.as<double>())
                    return false;
            return a.at(2).as<double>() > a.at(0).as<double>() &&
                   a.at(3).as<double>() > a.at(1).as<double>();
        };
        if (!d.contains("rect_um") || !rectangle(d.at("rect_um")))
            return prefix + "/rect_um";
        if (!d.contains("power_W") || !d.at("power_W").is_number() ||
            !std::isfinite(d.at("power_W").as<double>()) || d.at("power_W").as<double>() < 0)
            return prefix + "/power_W";
        total += d.at("power_W").as<double>();
        for (const auto& s : d.at("spots").array_range()) {
            if (!spots.insert(s.at("spot_id").as<std::string>()).second ||
                !rectangle(s.at("rect_um")))
                return prefix + "/spots";
            for (std::size_t j = 0; j < 4; ++j)
                if (j < 2 ? s.at("rect_um").at(j).as<double>() < d.at("rect_um").at(j).as<double>()
                          : s.at("rect_um").at(j).as<double>() > d.at("rect_um").at(j).as<double>())
                    return prefix + "/spots";
            if (!s.at("power_W").is_number() || !std::isfinite(s.at("power_W").as<double>()) ||
                s.at("power_W").as<double>() < 0)
                return prefix + "/spots";
        }
    }
    return total > 0 && std::isfinite(total) ? "" : "/dies";
}
Object snapshot(Object& state, const Object& r, const Rules& rules) {
    const bool building = r.at("op") == "build_snapshot";
    Object input = building ? r.at("case") : state;
    if (input.is_null())
        return failure("INVALID_INPUT", "/", "snapshot required");
    auto field = validate(input);
    if (!field.empty())
        return failure("INVALID_INPUT", field, "invalid case field");
    if (!rules)
        return failure("UNSUPPORTED", "/", "N1 and signed method lock required");
    if (building && r.contains("upstream_mW")) {
        std::size_t index = 0;
        const auto& detail = r.at("upstream_mW");
        // Detail applies to the explicitly selected first die, then its spots.
        auto& die = input["dies"][0];
        if (detail.size() != die.at("spots").size() + 1)
            return failure("INVALID_INPUT", "/upstream_mW", "incomplete power detail");
        auto watts = [&]() {
            const auto& value = detail.at(index++);
            if (!value.is_number() || !std::isfinite(value.as<double>()) || value.as<double>() < 0)
                throw std::runtime_error("invalid mW detail");
            return value.as<double>() / 1000.0;
        };
        die["power_W"] = watts();
        for (auto& spot : die["spots"].array_range())
            spot["power_W"] = watts();
    }
    const auto history_bytes = state.to_string();
    const auto history_copy = state;
    // Internal session operations are not fields of the screen-power/1 envelope.
    Object request;
    request["schema"] = "screen-power/1";
    // Bind to the same existing N1 lock; this is not numerical eligibility evidence.
    request["checker_lock_sha256"] =
        r.contains("checker_lock_sha256")
            ? r.at("checker_lock_sha256")
            : Object("a1f6495a5c1ad82958959a2f1c665573ea34f5655435116532a2e0baefe73769");
    request["case"] = input;
    request["edit"] = building ? Object::parse(R"({"op":"validate"})") : r.at("edit");
    auto reply = Object::parse(rules(request.to_string()));
    if (!reply.contains("ok") || !reply.at("ok").is_bool())
        return failure("INVALID_INPUT", "/", "malformed rule result");
    if (!reply.at("ok").as<bool>()) {
        if (!reply.contains("errors") || reply.at("errors").empty())
            return failure("INVALID_INPUT", "/", "rule rejection omitted errors");
        auto e = reply.at("errors").at(0);
        return failure(e.at("code").as<std::string>(), "/", "N1 rejected operation");
    }
    if (!reply.contains("case"))
        return failure("INVALID_INPUT", "/", "rule result omitted case");
    auto candidate = reply.at("case");
    field = validate(candidate);
    if (!field.empty())
        return failure("INVALID_INPUT", "/", "invalid rule result at " + field);
    // All identity, ownership and geometry except a requested translation are immutable.
    if (candidate.at("dies").size() != input.at("dies").size())
        return failure("INVALID_INPUT", "/", "changed die binding");
    for (std::size_t i = 0; i < input.at("dies").size(); ++i) {
        const auto& a = input.at("dies").at(i);
        const auto& b = candidate.at("dies").at(i);
        for (auto f : {"die_id", "layer_id", "material_id", "rect_um"})
            if (a.at(f) != b.at(f))
                return failure("INVALID_INPUT", "/", "changed die binding or geometry");
        for (const auto& s : b.at("spots").array_range()) {
            bool found = false;
            for (const auto& old : a.at("spots").array_range())
                if (old.at("spot_id") == s.at("spot_id")) {
                    found = true;
                    if (old.at("rect_um") != s.at("rect_um")) {
                        if (building || !r.contains("edit") || r.at("edit").at("op") != "move")
                            return failure("INVALID_INPUT", "/", "unexpected shape change");
                        const auto& delta = r.at("edit").at("delta_um");
                        for (std::size_t j = 0; j < 4; ++j)
                            if (s.at("rect_um").at(j).as<double>() !=
                                old.at("rect_um").at(j).as<double>() + delta.at(j % 2).as<double>())
                                return failure("INVALID_INPUT", "/", "invalid translation");
                    }
                }
            if (!found && !a.at("spots").empty())
                return failure("INVALID_INPUT", "/", "changed spot binding");
        }
    }
    const bool history_unchanged = history_copy.to_string() == history_bytes;
    state = candidate;
    Object out = reply;
    out["history_unchanged"] = history_unchanged;
    out["eligible"] = false;
    // A bound digest describes this preparatory input, never a formal lock or evidence.
    out["lock_digest_semantics"] = Object::parse(
        R"({"scope":"current-preparatory-input-only","formal_lock":false,"formal_evidence":false})");
    out["lock_digest_semantics"]["origin"] =
        r.contains("checker_lock_sha256") ? "caller-supplied" : "defaulted";
    if (r.contains("upstream_mW"))
        out["upstream_mW"] = r.at("upstream_mW");
    if (reply.contains("background_W")) {
        Object row;
        row["background_W"] = reply.at("background_W");
        out["rows"] = Object::array();
        out["rows"].push_back(row);
    }
    return out;
}
} // namespace chipcae::screen_sources::v1
