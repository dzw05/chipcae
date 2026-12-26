#pragma once
#include "canonical.hpp"

#include <algorithm>
#include <array>
#include <vector>
namespace chipcae::screen::test {
// Synthetic, axis-aligned construction observer. No temperatures or engineering
// checks are calculated here. The test's expected partition is separately frozen.
inline Json construct_blocks(const Json& input, const Json& selection) {
    const auto& axes = selection.at("axes_m");
    const auto& x = axes.at("x");
    const auto& y = axes.at("y");
    const auto& z = axes.at("z");
    struct Block {
        std::array<std::size_t, 6> bounds;
        std::int64_t source;
        std::string region;
    };
    std::vector<Block> blocks;
    auto in_rect = [](double x_um, double y_um, const Json& rect) {
        return x_um >= rect[0].as<double>() && x_um < rect[2].as<double>() &&
               y_um >= rect[1].as<double>() && y_um < rect[3].as<double>();
    };
    for (std::size_t k = 0; k + 1 < z.size(); ++k) {
        const auto zm = (z[k].as<double>() + z[k + 1].as<double>()) * 0.5e6;
        double height = 0;
        std::string layer;
        for (const auto& l : input.at("layers").array_range()) {
            const auto top = height + l.at("thickness_um").as<double>();
            if (zm >= height && zm < top)
                layer = text(l, "layer_id");
            height = top;
        }
        if (layer.empty())
            throw std::runtime_error("fixture z outside layer support");
        for (std::size_t j = 0; j + 1 < y.size(); ++j) {
            const auto ym = (y[j].as<double>() + y[j + 1].as<double>()) * 0.5e6;
            std::vector<Block> row;
            for (std::size_t i = 0; i + 1 < x.size(); ++i) {
                const auto xm = (x[i].as<double>() + x[i + 1].as<double>()) * 0.5e6;
                std::int64_t source = 0;
                auto region = layer;
                if (input.contains("material_blocks"))
                    for (const auto& b : input.at("material_blocks").array_range())
                        if (text(b, "layer_id") == layer && in_rect(xm, ym, b.at("rect_um"))) {
                            source = b.at("block_id").as<std::int64_t>();
                            region = "block/" + std::to_string(source);
                        }
                for (const auto& d : input.at("dies").array_range())
                    if (text(d, "layer_id") == layer && in_rect(xm, ym, d.at("rect_um"))) {
                        source = -1;
                        region = "die/" + text(d, "die_id");
                    }
                if (!row.empty() && row.back().region == region)
                    row.back().bounds[1] = i + 1;
                else
                    row.push_back({{i, i + 1, j, j + 1, k, k + 1}, source, region});
            }
            for (auto block : row) {
                auto existing = std::find_if(blocks.begin(), blocks.end(), [&](const auto& b) {
                    return b.region == block.region && b.bounds[0] == block.bounds[0] &&
                           b.bounds[1] == block.bounds[1] && b.bounds[3] == j && b.bounds[4] == k;
                });
                if (existing != blocks.end())
                    existing->bounds[3] = j + 1;
                else
                    blocks.push_back(std::move(block));
            }
        }
    }
    std::sort(blocks.begin(), blocks.end(), [](const auto& a, const auto& b) {
        return std::tie(a.bounds[4], a.bounds[2], a.bounds[0]) <
               std::tie(b.bounds[4], b.bounds[2], b.bounds[0]);
    });
    Json result = Json::object();
    result["block_source_ids"] = Json::array();
    result["block_bounds"] = Json::array();
    result["material_block_die_id"] = Json::null();
    for (const auto& b : blocks) {
        result["block_source_ids"].push_back(b.source);
        Json bounds = Json::array();
        for (auto v : b.bounds)
            bounds.push_back(v);
        result["block_bounds"].push_back(bounds);
    }
    return result;
}
} // namespace chipcae::screen::test
