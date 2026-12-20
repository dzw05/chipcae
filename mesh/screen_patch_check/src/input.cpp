#include "chipcae/mesh/screen_patch_check/v1.hpp"

#include <cmath>
#include <exception>
#include <jsoncons/json.hpp>

namespace chipcae::mesh::screen_patch_check::v1 {
ValidationReport validate_input(std::string_view text) {
    try {
        const auto value = jsoncons::json::parse(text);
        if (!value.is_object()) {
            return {false, "input must be an object"};
        }
        for (const auto* key : {"schema",
                                "domain",
                                "length_scale_si",
                                "blocks",
                                "patches",
                                "cells",
                                "faces",
                                "K",
                                "a",
                                "b",
                                "reference"}) {
            if (!value.contains(key)) {
                return {false, std::string("missing field: ") + key};
            }
        }
        if (value.at("schema").as<std::string>() != "patch-check/1") {
            return {false, "unsupported schema"};
        }
        const auto scale = value.at("length_scale_si").as<double>();
        if (!std::isfinite(scale) || scale <= 0) {
            return {false, "invalid SI length scale"};
        }
        const auto& domain = value.at("domain");
        if (!domain.is_array() || domain.size() != 6) {
            return {false, "domain must contain six integer coordinates"};
        }
        for (std::size_t axis = 0; axis < 3; ++axis) {
            if (!domain[axis].is_int64() || !domain[axis + 3].is_int64() ||
                domain[axis].as<int64_t>() >= domain[axis + 3].as<int64_t>()) {
                return {false, "invalid domain span"};
            }
        }
        return {true, "structural preflight only; full validation pending"};
    } catch (const std::exception&) {
        return {false, "invalid JSON or field type"};
    }
}
} // namespace chipcae::mesh::screen_patch_check::v1
