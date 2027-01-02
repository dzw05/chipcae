#pragma once
#include <chipcae/mesh/screen_axes/v1/mesh_plan.hpp>
#include <map>
#include <string_view>
#include <utility>

namespace chipcae::mesh::screen_axes::v1::detail {
using Id = std::int64_t;

inline double metres(double um) {
    return um * 1.e-6;
}

inline Error invalid(std::string field, std::string object = "case", std::string id = {}) {
    return {"INPUT_INVALID", std::move(field), std::move(object), std::move(id)};
}

// All views point into the caller's input for the duration of plan_mesh.
struct Source {
    const Rect& rect;
    const std::string& material;
    Id source_id;
    const std::string* die_id;
    std::size_t index;
};

struct Event {
    double y;
    bool start;
    std::size_t source;
};

struct Slice {
    double top_m;
    std::vector<Source> sources;
    std::vector<Event> events;
};

struct MaterialRef {
    const Material& material;
    Id row = -1;
};

struct Stack {
    std::map<std::string_view, MaterialRef> materials;
    std::vector<Slice> layers;
};

Result<Stack> validate(const MeshInput&);
Result<MeshPlan> make_axes(const Stack&, const AxisSeed&, const std::array<double, 2>&, Limits);
void build_blocks(const MeshInput&, Stack&, MeshPlan&);
} // namespace chipcae::mesh::screen_axes::v1::detail
