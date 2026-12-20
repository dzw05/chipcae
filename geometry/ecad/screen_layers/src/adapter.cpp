#include <chipcae/geometry/ecad/screen_layers/v1.hpp>

namespace chipcae::geometry::ecad::screen_layers {
// TEST-FIRST ONLY: deliberately no validation, mapping, projection or serialization.
AdaptResultV1 adapt_v1(const EcadModel&, const AdaptContextV1&) {
    return {std::nullopt, {{"NOT_IMPLEMENTED", "screen_layers/v1", "adapt_v1", "adapter absent"}}};
}
std::string serialize_v1(const ProjectionV1&) {
    return {};
}
AdaptResultV1 deserialize_v1(const std::string&) {
    return {std::nullopt,
            {{"NOT_IMPLEMENTED", "screen_layers/v1", "deserialize_v1", "reader absent"}}};
}
} // namespace chipcae::geometry::ecad::screen_layers
