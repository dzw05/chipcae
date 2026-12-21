#include <chipcae/io/screen_receipt/codec.hpp>
namespace chipcae::io::screen_receipt {
// Requires previously validated CV region ownership; this helper does not certify geometry.
Json material_cv_ids(const Json& input, const Json& cells, std::string_view material_id) {
    Json ids = Json(jsoncons::json_array_arg);
    for (const auto& cell : cells.array_range()) {
        std::string material;
        if (!cell.at("die_id").is_null()) {
            for (const auto& die : input.at("dies").array_range())
                if (die.at("die_id") == cell.at("die_id"))
                    material = die.at("material_id").as_string_view();
        } else {
            double bottom = 0;
            const double z = cell.at("xyz_m").at(2).as<double>() * 1e6;
            for (const auto& layer : input.at("layers").array_range()) {
                const double top = bottom + layer.at("thickness_um").as<double>();
                if (z >= bottom && z < top) {
                    material = layer.at("material_id").as_string_view();
                    break;
                }
                bottom = top;
            }
        }
        if (material.empty())
            throw CodecError(
                {"INTEGRITY_FAILED", "cv", "/cv/native_region_id", "region has no input material"});
        if (material == material_id)
            ids.push_back(cell.at("cv_id"));
    }
    return Json{jsoncons::json_object_arg, {{"cv_ids", ids}}};
}
} // namespace chipcae::io::screen_receipt
