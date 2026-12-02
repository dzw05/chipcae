#pragma once
#include "chipcae/adapt/estimators.hpp"

#include <array>
#include <cmath>
#include <cstdint>

namespace chipcae::adapt::cutcell {
using Vec3 = std::array<double, 3>;
inline Vec3 operator+(Vec3 a, const Vec3& b) {
    for (int i = 0; i < 3; ++i)
        a[i] += b[i];
    return a;
}
inline Vec3 operator-(Vec3 a, const Vec3& b) {
    for (int i = 0; i < 3; ++i)
        a[i] -= b[i];
    return a;
}
inline Vec3 operator-(Vec3 a) {
    for (double& x : a)
        x = -x;
    return a;
}
inline Vec3 operator*(Vec3 a, double b) {
    for (double& x : a)
        x *= b;
    return a;
}
inline Vec3 operator/(Vec3 a, double b) {
    return a * (1 / b);
}
inline double dot(const Vec3& a, const Vec3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
inline double norm(const Vec3& a) {
    return std::sqrt(dot(a, a));
}
struct Box {
    Vec3 lower{}, upper{1, 1, 1};
};
struct HalfSpace {
    Vec3 normal{};
    double offset{};
};
struct Region {
    int material{};
    std::vector<HalfSpace> planes;
};
struct Geometry {
    Box domain;
    std::vector<Region> regions;
    Result<bool> validate() const;
    // First containing region wins; no region means void. Material ids must be positive.
    int material_at(const Vec3&) const;
    std::vector<HalfSpace> cutting_planes() const;
};
double volume(const Box&);
} // namespace chipcae::adapt::cutcell
