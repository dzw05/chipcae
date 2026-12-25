#include <chipcae/geometry/ecad/ipc2581.hpp>
#include <chipcae/screen_sources/v1.hpp>
#include <cmath>
namespace chipcae::screen_sources::v1 {
Object adapt_ecad(const Object& r) {
    const auto& c = r.at("component");
    const auto& x = r.at("context");
    for (auto f : {"project_id", "namespace", "layer_id", "material_id", "dbu_m"})
        if (!x.contains(f))
            return failure("INVALID_INPUT", "/", "explicit bindings required");
    if ((x.contains("rotation_degrees") && x.at("rotation_degrees").as<double>() != 0) ||
        (x.contains("mirror") && x.at("mirror").as<bool>()) || !c.contains("outline") ||
        c.at("outline").size() != 4)
        return failure("INVALID_INPUT", "/", "controlled rectangle required");
    chipcae::geometry::ecad::Component component;
    component.id = c.at("id").as<std::string>();
    component.package = c.at("package").as<std::string>();
    for (std::size_t i = 0; i < 2; ++i)
        component.position[i] = c.at("position").at(i).as<std::int64_t>();
    auto scale = x.at("dbu_m").as<double>() * 1e6;
    Object points = Object::array();
    for (const auto& p : c.at("outline").array_range()) {
        Object q = Object::array();
        for (std::size_t i = 0; i < 2; ++i) {
            auto v = (p.at(i).as<double>() + static_cast<double>(component.position[i])) * scale;
            if (!std::isfinite(v) || v != std::trunc(v) || std::abs(v) >= 9007199254740992.0)
                return failure(
                    "INVALID_INPUT", "/", "DBU cannot be represented as integer micrometres");
            q.push_back(static_cast<std::int64_t>(v));
        }
        points.push_back(q);
    }
    if (points.at(0).at(1) != points.at(1).at(1) || points.at(1).at(0) != points.at(2).at(0) ||
        points.at(2).at(1) != points.at(3).at(1) || points.at(3).at(0) != points.at(0).at(0))
        return failure("INVALID_INPUT", "/", "outline is not a rectangle");
    Object candidate = x;
    candidate["source_id"] = component.id;
    candidate["package"] = component.package;
    candidate["object_type"] = "die";
    Object rect = Object::array();
    rect.push_back(points.at(0).at(0));
    rect.push_back(points.at(0).at(1));
    rect.push_back(points.at(2).at(0));
    rect.push_back(points.at(2).at(1));
    candidate["rect_um"] = rect;
    Object out;
    out["ok"] = true;
    out["candidate"] = candidate;
    return out;
}
} // namespace chipcae::screen_sources::v1
