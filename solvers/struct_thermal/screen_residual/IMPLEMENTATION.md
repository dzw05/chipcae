# Implementation and limits

The original acceptance assertions are unchanged. The implementation adapts the FMA TwoProd / TwoSum Dot2 principle from `solvers/fvm/src/residual_dd.hpp` without its PETSc dependency. Rows and reductions use deterministic host order; norms use explicit scaling and extended-precision reduction before forming the ratio. Relative residual is absent for an elementwise zero rhs. PC residual is diagnostic only. Results always retain `eligible=false`.

`InputV1` is a synthetic owning-array interface, not an authenticated production operator. Coordinates are `(j*nx+i)*nz+k`; g stores only positive-direction internal faces. Boundary conductance contributes to the diagonal; rhs must already contain eliminated reference loads. Independent balance uses axes, directional conductivity, bottom temperature, ambient temperature and area-normalized top film resistance. A zero film resistance is the exact Dirichlet limit. Sides 0–3 are insulated. Internal outward flux is recovered separately for every cell side, rather than copying a negated neighbor value. Boundary primitives do not come from production conductance records.

The binding architect ruling records green head CI, independent hy4flash-free approval, successful formal leaf acceptance, no conflicts, and successful predecessor main CI (PR #548, run 50585777802). The released revision is bc5ff3fcd98bf8a3dcf7536ecdeaa3e00a50f9c9; evidence: codex-1220/merge-train-1320/evidence/.

The local aggregate reports synthetic functional and resource evidence. Its UNVERIFIED diagnostics describe evidence available to this standalone executable; they do not withdraw the formal leaf acceptance recorded by the architect. Production dispatch eligibility remains governed by the existing interfaces and gates.
