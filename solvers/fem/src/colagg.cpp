#include "colagg.hpp"

namespace chipcae::fem {

// Test-first link stubs only. No aggregation, ownership, or solver behavior is
// implemented; construction always returns an empty hierarchy for assertions.
ColaggHierarchy::~ColaggHierarchy() = default;
ColaggHierarchy::ColaggHierarchy(ColaggHierarchy&&) noexcept = default;
ColaggHierarchy& ColaggHierarchy::operator=(ColaggHierarchy&&) noexcept = default;

ColaggHierarchy build_colagg_hierarchy(Mat,
                                       const ColaggMaps&,
                                       const ColaggCoordinates&,
                                       const ColaggConstraints&,
                                       const ColaggOptions&) {
    return {};
}

void setup_colagg_ksp(KSP, Mat, const ColaggHierarchy&, Mat, Mat, const ColaggOptions&) {}

ColaggSolveRecord solve_colagg(KSP, Vec, Vec, Mat, const ColaggOptions&) {
    return {};
}

} // namespace chipcae::fem
