#include "chipcae/struct_thermal/screen_residual/v1.hpp"
// TEST-FIRST link stubs only. Replace these bodies in the implementation pass.
namespace chipcae::struct_thermal::screen_residual {
Status compare(Gate, double) {
    return Status::unimplemented;
}
ResultV1 evaluate_residual(const InputV1&) {
    return {};
}
ResultV1 evaluate_balance(const InputV1&) {
    return {};
}
ResultV1 validate_binding(const BindingV1&, const BindingV1&) {
    return {};
}
std::size_t cell_id(std::size_t, std::size_t, std::size_t, std::size_t, std::size_t) {
    return static_cast<std::size_t>(-1);
}
} // namespace chipcae::struct_thermal::screen_residual
