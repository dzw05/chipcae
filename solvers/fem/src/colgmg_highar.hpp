#pragma once

#include "chipcae/solvers/fem/colgmg_highar.hpp"

namespace chipcae::fem::detail {

// Preserve the private test interface while sharing the public solve contract.
using fem::ColgmgHighArInput;
using fem::ColgmgHighArOptions;
using fem::ColgmgHighArRecord;
using fem::ColgmgHighArUnsupported;
using fem::solve_colgmg_highar;

struct ColgmgHighArHierarchy { // owns P, A_c; move-only
    Mat P = nullptr;
    Mat A_c = nullptr;
    PetscInt n_aggregates = 0, n_rank3_aggregates = 0, coarse_n = 0;
    ~ColgmgHighArHierarchy();
    ColgmgHighArHierarchy() = default;
    ColgmgHighArHierarchy(const ColgmgHighArHierarchy&) = delete;
    ColgmgHighArHierarchy& operator=(const ColgmgHighArHierarchy&) = delete;
    ColgmgHighArHierarchy(ColgmgHighArHierarchy&&) noexcept;
    ColgmgHighArHierarchy& operator=(ColgmgHighArHierarchy&&) noexcept;
};

ColgmgHighArHierarchy build_colgmg_highar(const ColgmgHighArInput& in);
void setup_colgmg_highar_ksp(KSP ksp,
                             const ColgmgHighArInput& in,
                             ColgmgHighArHierarchy& h,
                             const ColgmgHighArOptions& opt = {});
} // namespace chipcae::fem::detail
