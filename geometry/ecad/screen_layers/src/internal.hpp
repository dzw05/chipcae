#pragma once
#include <chipcae/geometry/ecad/screen_layers/v1.hpp>
#include <stdexcept>
namespace chipcae::geometry::ecad::screen_layers::detail {
struct Rejection {
    DiagnosticV1 diagnostic;
};
[[noreturn]] inline void reject(std::string source,
                                std::string field,
                                std::string reason,
                                std::string code = "INPUT_INVALID") {
    throw Rejection{{std::move(code), std::move(source), std::move(field), std::move(reason)}};
}
void seal(const InputRefV1&, const std::string&, const std::string&);
void evidence(const AdaptContextV1&, bool, bool verify_files = true);
void validate_projection(const ProjectionV1&);
void project(const EcadModel&, const AdaptContextV1&, ProjectionV1&);
void requirements(ProjectionV1&);
} // namespace chipcae::geometry::ecad::screen_layers::detail
