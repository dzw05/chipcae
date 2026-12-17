#pragma once

#include "chipcae/schema/stack.hpp"
#include "chipcae/solve/case_loader.hpp"

// Stack import uses the guards without linking the MFEM solver backend.
#ifdef CHIPCAE_ENABLE_MFEM
#include "chipcae/material/copper_laminate.hpp"
#include "vertical_mixing.hpp"

#include <cmath>
#endif

namespace chipcae::solve::detail {
inline void require_planar_metal_copper(const chipcae::mesh::Layer& layer) {
    if (!layer.copper)
        return;
    const auto& copper = *layer.copper;
    if (copper.role != "metal")
        throw InputError(ErrorCode::INPUT_INVALID,
                         "INPUT_INVALID: layer " + layer.name + " copper role " + copper.role +
                             " not supported until solve-via-vertical-mixing");
    if (copper.orientation != "planar")
        throw InputError(ErrorCode::INPUT_INVALID,
                         "INPUT_INVALID: layer " + layer.name + " copper orientation " +
                             copper.orientation + " not supported until solve-via-vertical-mixing");
}

inline void validate_copper_role(const chipcae::mesh::Layer& layer) {
    if (layer.copper && layer.copper->role != "metal" && layer.copper->role != "opening")
        throw InputError(ErrorCode::INPUT_INVALID,
                         "INPUT_INVALID: layer " + layer.name + " invalid copper role '" +
                             layer.copper->role + "'");
}

inline void validate_copper_entry(const chipcae::mesh::Layer& layer) {
    if (!layer.copper)
        return;
    validate_copper_role(layer);
    const auto& copper = *layer.copper;
    if (copper.orientation != "planar" && copper.orientation != "vertical")
        throw InputError(ErrorCode::INPUT_INVALID,
                         "INPUT_INVALID: layer " + layer.name + " invalid copper orientation '" +
                             copper.orientation + "'");
    if (copper.role == "opening" && copper.orientation == "vertical")
        throw InputError(ErrorCode::INPUT_INVALID,
                         "INPUT_INVALID: layer " + layer.name +
                             " copper role opening forbids orientation vertical");
}

#ifdef CHIPCAE_ENABLE_MFEM
inline const Material& copper_inclusion(const RunInputs& inputs,
                                        const chipcae::mesh::Layer& layer) {
    const auto& reference = layer.copper->metal;
    const auto found = inputs.materials.find(reference);
    if (found != inputs.materials.end())
        return found->second;
    // A missing reference bypasses dispatch. Keep enum diagnostics first on this path too.
    validate_copper_entry(layer);
    throw InputError(ErrorCode::MATERIAL_MAPPING_MISSING, "material mapping missing: " + reference);
}

inline void copper_entry_conductivity(
    const chipcae::mesh::Layer& layer, double base_k, double inclusion_k, double f, double* k) {
    validate_copper_entry(layer);
    if (layer.copper && layer.copper->orientation == "vertical")
        return copper_vertical_conductivity(base_k, inclusion_k, f, k);
    vertical_detail::validate_fraction(f);
    if (layer.copper && layer.copper->role == "opening" &&
        (!std::isfinite(base_k) || base_k <= 0 || !std::isfinite(inclusion_k) || inclusion_k <= 0))
        throw InputError(ErrorCode::INPUT_INVALID,
                         "invalid opening conductivity in layer " + layer.name);
    material::copper_laminate_conductivity(base_k, inclusion_k, f, k);
}

inline Constitutive copper_entry_mixture(const chipcae::mesh::Layer& layer,
                                         const Material& base,
                                         const Material& inclusion,
                                         double f) {
    validate_copper_entry(layer);
    if (layer.copper && layer.copper->orientation == "vertical") {
        // The vertical law validates interior phases but delegates pure phases
        // straight to the unchecked laminate.
        if (f == 0)
            vertical_detail::validate_phase(base, "matrix");
        else if (f == 1)
            vertical_detail::validate_phase(inclusion, "inclusion");
        return mixture_vertical(base, inclusion, f);
    }
    vertical_detail::validate_fraction(f);
    if (layer.copper && layer.copper->role == "opening") {
        // As in mixture(), an elastic phase with zero volume is unused.
        if (f < 1)
            vertical_detail::validate_phase(base, "opening matrix");
        if (f > 0)
            vertical_detail::validate_phase(inclusion, "opening fill");
    }
    return mixture(base, inclusion, f);
}
#endif
} // namespace chipcae::solve::detail
