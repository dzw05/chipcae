# Review 0d112d81 — fix record

Regression test: `tests/review_0d112d81.cpp` (ctest `struct_thermal_review_0d112d81`, returns 47 on failure).
Acceptance unchanged: true-residual gate 1e-12 with the original norm, balance tolerances as in `tests/test_thermal.cpp:48,53`.
Red at 8f8213d0: only `must3_box_count_bounded` failed (failures=1). Green: failures=0; module ctest 24/24.

| MUST | Outcome |
|---|---|
| 1 `assembly.cpp:61-64` non-finite `side_W` | Already fixed in 8f8213d0 (`assembly.cpp:69-71`, `:169-171`, after this commit); covered by `tests/rb1.cpp:288`. |
| 2 `surface.hpp:8-10` xy containment, lo<hi | Already fixed in 8f8213d0 (`surface.hpp:11-15`, after this commit); covered by `tests/rb1.cpp:296`. |
| 3 unbounded assembly JSON | Fixed: arrays longer than the existing `detail::max_sources` (`src/limits.hpp:9`) are rejected as `assembly: too many boxes`. No new limit value introduced. Reproduced red. |
| 4 coarse boundary conductance | Not a solution-accuracy defect: the series/parallel aggregation only builds the multigrid preconditioner; the solution is gated by the fine operator's true residual. Documented at `multigrid.cpp` and covered with graded axes, six different boundary declarations and diag3 contrast for all three operators (residual, cell/global balance, face closure, operator agreement). Green before and after. |
| 5 overlapping surface rectangles / loads | Overlap adds, the same documented rule as volume sources (`thermal.hpp` "overlaps add"); identical rectangles stay rejected. `Result::loads` order is now documented (user sources, then surface sources at `sources.size()+m`) and tested. No output format change. |
| 6 `audit.cpp:128-132,157-161` Robin residual | Not changed. The suggested face temperature `u - q*(0.5*width/k)/area` is algebraically the same as the existing `u - q/g` (`g = area/(0.5*width/k)`, `audit.cpp:125`), so it would not change the value. Making the Robin check independent would change the audit contract, which is frozen by the project ruling on the audit (audit unchanged); left to the reviewer/project lead. |
| 7 double validate in `solve_impl` | Fixed: one validation pass. Problem and user sources are checked first (original error precedence), then only the surface-converted sources, sharing one intersection budget and re-checking the source count. The single `validate` timing sample now spans the whole pass. The Problem copy stays because defaults and surface sources are added to it. No red reproduction (performance/structure item); behaviour locked by `must7_*` tests. |
