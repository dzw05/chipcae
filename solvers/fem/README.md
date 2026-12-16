# solvers/fem

热应力与翘曲的有限元求解器。

这是旗舰功能所在模块。有条件采用 MFEM 作为并行非结构网格、有限元空间和组装的底座，前提是通过薄层多材料弹性原型 P1。实体壳、防自锁、温度相关各向异性以及 Prony+WLF 粘弹性在 MFEM 之上自研。

## Product thermoelastic assembly

`product_thermoelastic.hpp` is the shared, sparse assembly/solve entry point used by the solve
application and the bounded manufactured tests. It assembles Hex27 Q2 and simple extruded prism VEM
k=1/k=2, keeps source-CV identities through `fvm::map_temperature`, integrates thermal eigenstrain
against projected strains, and statically condenses k=2 cell means. Shared k=1/Hex27 faces restrict
Q2 nodes to the bilinear corner trace. Shared k=2/Hex27 faces identify perimeter values and map the
normalized face moment with the tensor Simpson rule. Face means are functionals, including when
integrating prescribed displacement.

The new `fem_vem.solid` application family uses this entry point; the existing `fem.solid` and FVM
mechanics paths keep their meanings. `x-vem-order` selects 1 or 2 (2 when omitted). Thermal loading
uses `fvm.conduction` or the existing uniform-temperature load. `solver.linear.preconditioner` is
mandatory, checked from the original input key, with I22's allowed set. `gamg` and `boomeramg` are
explicit comparison requests, not an adopted default. `pmg_colagg` is recognized but fails because
this tree does not contain that hierarchy; it is never aliased to `column_gmg` or LU. BoomerAMG's
rigid-vector interpolation follows the [PETSc PCHYPRE
options](https://petsc.org/release/manualpages/PC/PCHYPRE/).

The product solver tests the entry-wise reduced RHS for exact zero and computes scaled physical
free-row norms. Nonzero-RHS success requires a positive final KSP reason and the binary64
multiplicative residual gate `||r|| <= 1e-7 ||f||`. No absolute residual floor or direct-solve
fallback is present. Rigid modes are checked even for zero RHS. Explicit solver/PC types are
observed after setup.

Current boundaries are deliberately visible: isotropic materials, conforming planar shared faces and
simple extruded cut prisms. Unsupported hanging interfaces, near-coincident unmerged nodes, mixed
k1/k2 interfaces, disconnected parents, non-prismatic cuts and sub-1% cells lacking an M2 aggregate
export fail closed. The application exports vertex functionals and does not call a face mean a point
value. General adaptive global mesh connectivity remains an M2 interface gap.

## Coupled manufactured verification

The product loop tests solve `T=1+x-2*x^3+x^4`, `k=1`, with source `12*x*(1-x)`, exact endpoint
Dirichlet data and insulated lateral faces. FV source values are analytic cell averages. Total
source power is exactly 2. Mechanics uses `E=2, nu=0` and `u=(0,0,g(x)+alpha*z*T(x))`, where
`g=(x-1/2)^4+c*(x-1/2)^2` and `alpha=0.01`. The positive closed-loop case has `c=1`. A nonconvex
stress case (`c=-1/18`) is also retained to check that an oscillating QoI trajectory fails closed.
The enforced `ux=uy=0` subspace has body `fz=-(12*x^2-12*x+3+2*c)+12*alpha*z*x*(1-x)`, endpoint
displacement data and natural lateral z traction. Thermal eigenstrain consumes the *solved* FV
field. Two transparent manufactured materials have identical coefficients, so their actual expansion
contrast is zero. Their y=1/2 interface is present at every level. The traction reference integrates
the explicit polynomial `T^2` analytically. Independent five-point quadrature evaluates numerical
traction; k=1 uses its constant projected thermal stress and Q2/k=2 use the transferred P1
temperature. The test fits/removes the numerical plane with equal weights on the actual top point
DOFs, excluding VEM means, as required by the sampling contract. The positive case's analytic PV is
`5*(1-alpha)/16`; the nonconvex minimum follows from `s^2=(1.5*alpha-c)/(2*(1+alpha))`, `s=x-1/2`.

Both equilibrated and DWR goal estimates use independently assembled one-dimensional trace
equilibrium/adjoint systems, including the discrete trace's algebraic residual. The forcing,
continuity and Dirichlet constitutive mean determine the reconstructed flux/stress. Moving-extremum
corrections are explicit. The equilibrated goal adjoints are projected onto P2 in a shifted Legendre
basis; the omitted orthogonal cubic component contributes a certified triangle bound from the
reconstructed correction, independently of the analytic true error. The test requires a nonunit
traction-effectivity witness. This is a manufactured invariant-subspace check: its exact polynomial
flux reconstruction is **not** general packaging accuracy certification, nor a production
general-purpose 3D estimator adapter. The displacement field is outside both VEM polynomial spaces.

All three goals require both estimator families, declared effectivity bands, Roache GCI, measured
RSS, and the 1%/2%/5% dimensionless doors. A 4x2x1 M2 tensor background seeds the loop. Uniform bulk
marking (theta=1) and isotropic refinement retain its aspect ratio; actual free mechanics DOFs and
thermal CV counts determine effective `h=N^(-1/3)`. The theoretical goal order is 2 and the maximum
background count is 512 and the named DOF budget is 20000. M2 cuts every output leaf after closure.
