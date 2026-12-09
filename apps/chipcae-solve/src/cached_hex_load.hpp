#pragma once

// Axis-aligned background hexes share one load vector when the coefficient
// agrees at every quadrature point of the same rule the integrator uses.
// Agreement is relative 1e-12, so roundoff does not flip the decision and a
// coefficient that actually changes inside the element is integrated directly.
// A cache hit copies that first integral.

#include <bit>
#include <cmath>
#include <cstdint>
#include <mfem.hpp>
#include <unordered_map>

namespace chipcae::solve {

class ThermalForce : public mfem::LinearFormIntegrator {
    mfem::Coefficient& stress_;

public:
    explicit ThermalForce(mfem::Coefficient& stress) : stress_(stress) {}
    using mfem::LinearFormIntegrator::AssembleRHSElementVect;
    void AssembleRHSElementVect(const mfem::FiniteElement& element,
                                mfem::ElementTransformation& transformation,
                                mfem::Vector& vector) override {
        const int ndof = element.GetDof();
        mfem::DenseMatrix gradient(ndof, 3);
        vector.SetSize(ndof * 3);
        vector = 0.0;
        const auto& rule =
            IntRule ? *IntRule
                    : mfem::IntRules.Get(element.GetGeomType(), 2 * element.GetOrder() + 1);
        for (int q = 0; q < rule.GetNPoints(); ++q) {
            const auto& ip = rule.IntPoint(q);
            transformation.SetIntPoint(&ip);
            element.CalcPhysDShape(transformation, gradient);
            const double weight =
                ip.weight * transformation.Weight() * stress_.Eval(transformation, ip);
            for (int component = 0; component < 3; ++component)
                for (int i = 0; i < ndof; ++i)
                    vector(i + component * ndof) += weight * gradient(i, component);
        }
    }
};

class CachedHexLoad : public mfem::LinearFormIntegrator {
    ThermalForce inner_;
    mfem::Coefficient& stress_;
    struct Key {
        int attribute = 0;
        std::uint64_t hx = 0, hy = 0, hz = 0, load = 0;
        bool operator==(const Key& other) const {
            return attribute == other.attribute && hx == other.hx && hy == other.hy &&
                   hz == other.hz && load == other.load;
        }
    };
    struct Hash {
        std::size_t operator()(const Key& key) const {
            std::size_t h = static_cast<std::size_t>(key.attribute);
            for (std::uint64_t part : {key.hx, key.hy, key.hz, key.load})
                h ^= part + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        }
    };
    std::unordered_map<Key, mfem::Vector, Hash> cache_;

    static bool
    axis_aligned(mfem::ElementTransformation& transformation, double& hx, double& hy, double& hz) {
        if (transformation.GetGeometryType() != mfem::Geometry::CUBE)
            return false;
        const mfem::IntegrationPoint& center = mfem::Geometries.GetCenter(mfem::Geometry::CUBE);
        transformation.SetIntPoint(&center);
        const mfem::DenseMatrix& jacobian = transformation.Jacobian();
        const double scale = std::max(
            {std::abs(jacobian(0, 0)), std::abs(jacobian(1, 1)), std::abs(jacobian(2, 2)), 1.0});
        const double off = std::abs(jacobian(0, 1)) + std::abs(jacobian(0, 2)) +
                           std::abs(jacobian(1, 0)) + std::abs(jacobian(1, 2)) +
                           std::abs(jacobian(2, 0)) + std::abs(jacobian(2, 1));
        if (!(off <= 1e-12 * scale))
            return false;
        hx = jacobian(0, 0);
        hy = jacobian(1, 1);
        hz = jacobian(2, 2);
        return true;
    }

    // True when every sample of the assembly rule matches the first within
    // 1e-12 relative to max(|value|, 1). Those are the only samples the
    // uncached integrator reads.
    bool constant_on_rule(mfem::ElementTransformation& transformation,
                          const mfem::IntegrationRule& rule,
                          double& value) const {
        if (rule.GetNPoints() == 0)
            return false;
        value = stress_.Eval(transformation, rule.IntPoint(0));
        const double scale = std::max(std::abs(value), 1.0);
        for (int q = 1; q < rule.GetNPoints(); ++q) {
            const double sample = stress_.Eval(transformation, rule.IntPoint(q));
            if (!(std::abs(sample - value) <= 1e-12 * scale))
                return false;
        }
        return true;
    }

public:
    explicit CachedHexLoad(mfem::Coefficient& stress) : inner_(stress), stress_(stress) {}
    using mfem::LinearFormIntegrator::AssembleRHSElementVect;
    void AssembleRHSElementVect(const mfem::FiniteElement& element,
                                mfem::ElementTransformation& transformation,
                                mfem::Vector& vector) override {
        double hx = 0, hy = 0, hz = 0;
        if (IntRule || !axis_aligned(transformation, hx, hy, hz)) {
            inner_.SetIntRule(IntRule);
            inner_.AssembleRHSElementVect(element, transformation, vector);
            return;
        }
        const auto& rule = mfem::IntRules.Get(element.GetGeomType(), 2 * element.GetOrder() + 1);
        double load = 0;
        if (!constant_on_rule(transformation, rule, load)) {
            inner_.SetIntRule(nullptr);
            inner_.AssembleRHSElementVect(element, transformation, vector);
            return;
        }
        const Key key{transformation.Attribute,
                      std::bit_cast<std::uint64_t>(hx),
                      std::bit_cast<std::uint64_t>(hy),
                      std::bit_cast<std::uint64_t>(hz),
                      std::bit_cast<std::uint64_t>(load)};
        const auto found = cache_.find(key);
        if (found == cache_.end()) {
            inner_.SetIntRule(nullptr);
            inner_.AssembleRHSElementVect(element, transformation, vector);
            cache_.emplace(key, vector);
        } else
            vector = found->second;
    }
};

} // namespace chipcae::solve
