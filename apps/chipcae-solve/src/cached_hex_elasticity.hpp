#pragma once

// Same rule as CachedHexLoad: an axis-aligned cube with no caller rule reuses
// the first element matrix for that attribute and edge lengths. A hit is a copy
// of that integral.

#include <bit>
#include <cstdint>
#include <mfem.hpp>
#include <unordered_map>

namespace chipcae::solve {

class CachedHexElasticity : public mfem::BilinearFormIntegrator {
    mfem::ElasticityIntegrator inner_;
    struct Key {
        int attribute = 0;
        std::uint64_t hx = 0, hy = 0, hz = 0;
        bool operator==(const Key& other) const {
            return attribute == other.attribute && hx == other.hx && hy == other.hy &&
                   hz == other.hz;
        }
    };
    struct Hash {
        std::size_t operator()(const Key& key) const {
            std::size_t h = static_cast<std::size_t>(key.attribute);
            for (std::uint64_t part : {key.hx, key.hy, key.hz})
                h ^= part + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        }
    };
    std::unordered_map<Key, mfem::DenseMatrix, Hash> cache_;

public:
    CachedHexElasticity(mfem::Coefficient& lambda, mfem::Coefficient& mu) : inner_(lambda, mu) {}
    void AssembleElementMatrix(const mfem::FiniteElement& element,
                               mfem::ElementTransformation& transformation,
                               mfem::DenseMatrix& matrix) override {
        if (IntRule || element.GetGeomType() != mfem::Geometry::CUBE) {
            inner_.SetIntRule(IntRule);
            inner_.AssembleElementMatrix(element, transformation, matrix);
            return;
        }
        const mfem::IntegrationPoint& center = mfem::Geometries.GetCenter(mfem::Geometry::CUBE);
        transformation.SetIntPoint(&center);
        const mfem::DenseMatrix& jacobian = transformation.Jacobian();
        const double scale = std::max(
            {std::abs(jacobian(0, 0)), std::abs(jacobian(1, 1)), std::abs(jacobian(2, 2)), 1.0});
        const double off = std::abs(jacobian(0, 1)) + std::abs(jacobian(0, 2)) +
                           std::abs(jacobian(1, 0)) + std::abs(jacobian(1, 2)) +
                           std::abs(jacobian(2, 0)) + std::abs(jacobian(2, 1));
        if (!(off <= 1e-12 * scale)) {
            inner_.SetIntRule(nullptr);
            inner_.AssembleElementMatrix(element, transformation, matrix);
            return;
        }
        const Key key{transformation.Attribute,
                      std::bit_cast<std::uint64_t>(jacobian(0, 0)),
                      std::bit_cast<std::uint64_t>(jacobian(1, 1)),
                      std::bit_cast<std::uint64_t>(jacobian(2, 2))};
        const auto found = cache_.find(key);
        if (found == cache_.end()) {
            inner_.SetIntRule(nullptr);
            inner_.AssembleElementMatrix(element, transformation, matrix);
            cache_.emplace(key, matrix);
        } else
            matrix = found->second;
    }
};

} // namespace chipcae::solve
