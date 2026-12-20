#include <chipcae/io/screen_receipt/codec.hpp>
namespace chipcae::io::screen_receipt {
// Requires previously validated CV region ownership; this helper does not certify geometry.
Json material_cv_ids(const Json& input, const Json& cells, std::string_view material_id) {
    Json ids = Json::array();
    for (const auto& cell : cells) {
        std::string material;
        if (!cell.at("die_id").is_null()) {
            for (const auto& die : input.at("dies"))
                if (die.at("die_id") == cell.at("die_id"))
                    material = die.at("material_id");
        } else {
            double bottom = 0;
            const double z = cell.at("xyz_m").at(2).get<double>() * 1e6;
            for (const auto& layer : input.at("layers")) {
                const double top = bottom + layer.at("thickness_um").get<double>();
                if (z >= bottom && z < top) {
                    material = layer.at("material_id");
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
    return Json{{"cv_ids", ids}};
}
} // namespace chipcae::io::screen_receipt
