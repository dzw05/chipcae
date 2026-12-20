#include "subject.hpp"

// Red phase only. Link the real comparison adapter in place of this file.
// No fabricated measurements, decisions or successful error handling.
namespace acceptance::subject {
Report compare(const Plan&) {
    return {};
}
OperatorCheck compare_ax(const Field&, const Field&) {
    return {};
}
std::string review(const Plan&, const Report&) {
    return {};
}
Decision assess(const GateInput&) {
    return {};
}
Dispatch dispatch(std::string_view, std::string_view) {
    return {};
}
IndexMap indices(std::size_t, std::size_t, std::size_t) {
    return {};
}
std::string validate_case(std::string_view) {
    return {};
}
std::string write_f8(const std::filesystem::path&, const Field&) {
    return {};
}
Field read_f8(const std::filesystem::path&) {
    return {};
}
} // namespace acceptance::subject
