#pragma once
#include "colgmg_highar.hpp"

#include <mfem.hpp>
#include <optional>
#include <string>
#include <vector>

namespace chipcae::solve {

// TEST-FIRST placeholders only. No product target includes this internal header.
// Replace these inert bodies when implementing the acceptance contract.
struct ColgmgHighArStack {
    double max_element_ar = 0;
    int max_elems_per_layer = 0;
    bool highar = false;
    bool thin = false;
    std::string stack_class;
};

inline ColgmgHighArStack classify_colgmg_highar_stack(const mfem::Mesh&, const std::vector<int>&) {
    return {};
}

inline std::optional<std::string> colgmg_highar_unsupported(int, bool, bool, bool, bool, double) {
    return std::nullopt;
}

struct ColgmgHighArProductResult {
    fem::detail::ColgmgHighArRecord record;
    double residual = 0;
};

inline ColgmgHighArProductResult solve_colgmg_highar_product(const mfem::FiniteElementSpace&,
                                                             const mfem::SparseMatrix&,
                                                             const mfem::Array<int>&,
                                                             const mfem::Vector&,
                                                             mfem::Vector&,
                                                             double,
                                                             int) {
    return {};
}

inline std::string format_colgmg_highar_log(const ColgmgHighArProductResult&,
                                            const ColgmgHighArStack&) {
    return {};
}

} // namespace chipcae::solve
