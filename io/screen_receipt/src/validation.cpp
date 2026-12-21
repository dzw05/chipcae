#include <algorithm>
#include <bit>
#include <chipcae/io/screen_receipt/codec.hpp>
#include <cmath>
namespace chipcae::io::screen_receipt {
Json numerical_gate(std::string_view gate,
                    double value,
                    bool evidence,
                    std::span<const double> applicable) {
    const bool residual = gate == "residual_relative";
    if (!residual && gate != "max_cell_abs_W" && gate != "global_W" && gate != "xmin" &&
        gate != "xmax" && gate != "ymin" && gate != "ymax")
        throw CodecError({"UNSUPPORTED", "checks", "/checks", "unknown numerical gate"});
    double threshold = residual ? 3e-10 : gate == "max_cell_abs_W" ? 1e-8 : 1e-9;
    for (double limit : applicable) {
        if (!std::isfinite(limit) || limit <= 0)
            throw CodecError({"INPUT_INVALID", "checks", "/checks", "invalid applicable limit"});
        threshold = std::min(threshold, limit);
    }
    if (!std::isfinite(value))
        throw CodecError({"INPUT_INVALID", "checks", "/checks", "nonfinite check value"});
    const bool pass = residual ? value >= 0 && value <= threshold : std::abs(value) < threshold;
    return Json{jsoncons::json_object_arg,
                {{"status",
                  !pass      ? "FAIL"
                  : evidence ? "PASS"
                             : "UNVERIFIED"},
                 {"eligible", false},
                 {"value", value},
                 {"threshold", threshold}}};
}
Json temperature(std::string_view kind,
                 double native,
                 double ambient,
                 const Json& stress_free,
                 double reported) {
    if (kind == "relative_stress_free" && stress_free.is_null())
        throw CodecError({"REFERENCE_MISSING",
                          "M01",
                          "/model/temperature_kind",
                          "stress-free original missing"});
    double converted;
    if (kind == "summary")
        converted = native;
    else if (kind == "absolute_K")
        converted = native - 273.15;
    else if (kind == "relative_stress_free")
        converted = ambient + (native - (ambient - stress_free.as<double>()));
    else
        throw CodecError(
            {"UNSUPPORTED", "M01", "/model/temperature_kind", "unknown temperature convention"});
    if (!std::isfinite(converted) || !std::isfinite(reported) ||
        std::bit_cast<std::uint64_t>(converted) != std::bit_cast<std::uint64_t>(reported))
        throw CodecError({"VERIFICATION_FAILED",
                          "D1",
                          "/dies/0/peak_C",
                          "reported temperature differs from conversion"});
    return Json{jsoncons::json_object_arg, {{"temperature_C", converted}}};
}
} // namespace chipcae::io::screen_receipt
