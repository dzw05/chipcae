#pragma once
#include "chipcae/adapt/cutcell/vem1.hpp"

#include <functional>
namespace chipcae::adapt::cutcell {
// Exact through degree two. Signed fans over retained convex pieces also integrate agglomerates.
double integrate_cell(const Mesh&, std::size_t, const std::function<double(const Vec3&)>&);
double integrate_face(const Mesh&, const Face&, const std::function<double(const Vec3&)>&);
double integrate_face_field(const Mesh&, const Face&, const Field&, std::size_t component = 0);
struct Quadratic {
    Vec3 origin{};
    double scale{1};
    std::array<double, 10> coefficients{};
    double operator()(const Vec3&) const;
};
Result<std::vector<std::array<Quadratic, 3>>> enrich(const Mesh&, const Field&);
} // namespace chipcae::adapt::cutcell
