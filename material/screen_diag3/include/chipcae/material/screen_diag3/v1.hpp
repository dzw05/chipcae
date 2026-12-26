#pragma once
#include <array>
#include <chipcae/material/material_params.hpp>
#include <functional>
#include <jsoncons/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <vector>
namespace chipcae::material::screen_diag3::v1 {
// Caller owns Kokkos initialization. Input arrays stay contiguous in process.
std::vector<unsigned char>
check_tensors(std::span<const std::array<double, 3>> tensors, double lower, double upper);
// Internal acceptance seam; not an extension of a frozen input schema.
jsoncons::json evaluate(const jsoncons::json& request, std::span<const MaterialParams> materials);
struct RecheckRequest {
    std::string stage;
    jsoncons::json after_context;
    std::string after_binding_sha256;
    std::string upstream_result_sha256;
};
struct RecheckEvidence {
    std::string producer;
    std::string input_binding_sha256;
    std::string result_sha256;
    std::string field_sha256;
};
using RecheckFn = std::function<std::optional<RecheckEvidence>(const RecheckRequest&)>;
struct RecheckServices {
    RecheckFn projection, recovery;
};
jsoncons::json
evaluate(const jsoncons::json&, std::span<const MaterialParams>, const RecheckServices&);
} // namespace chipcae::material::screen_diag3::v1
