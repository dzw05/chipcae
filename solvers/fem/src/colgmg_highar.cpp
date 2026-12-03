#include "colgmg_highar.hpp"

namespace chipcae::fem::detail {

// TEST-FIRST link stubs only. No hierarchy, preconditioner, or solve is implemented.
// Empty results intentionally fail the acceptance assertions on valid inputs.
ColgmgHighArHierarchy::~ColgmgHighArHierarchy() = default;
ColgmgHighArHierarchy::ColgmgHighArHierarchy(ColgmgHighArHierarchy&&) noexcept = default;
ColgmgHighArHierarchy& ColgmgHighArHierarchy::operator=(ColgmgHighArHierarchy&&) noexcept = default;

ColgmgHighArHierarchy build_colgmg_highar(const ColgmgHighArInput&) {
    return {};
}

void setup_colgmg_highar_ksp(KSP,
                             const ColgmgHighArInput&,
                             ColgmgHighArHierarchy&,
                             const ColgmgHighArOptions&) {}

ColgmgHighArRecord
solve_colgmg_highar(KSP, Vec, Vec, const ColgmgHighArInput&, const ColgmgHighArOptions&) {
    return {};
}

} // namespace chipcae::fem::detail
