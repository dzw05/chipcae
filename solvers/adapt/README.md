# Adaptive estimator and stopping module

`chipcae::adapt` is a C++20 library with no numerical backend dependency. The
repository adds it from `solvers/fem/CMakeLists.txt`; it can also be configured
on its own to build only the new verification targets. It does not change M2
interfaces or wire an adaptive loop into the application CLI.

## Reconstruction and goal error

An adapter supplies coefficients of an H(div) polynomial flux/stress space,
its complementary-energy Gram matrix M, and independent constraints B s = b.
B must include elementwise divergence, normal continuity across *all* internal
faces, and prescribed Neumann data. Elastic stress basis tensors must be
symmetric. Material interfaces use the same shared normal traction, with
constitutive compliance integrated on each material piece. Essential data are
represented in the conforming primal field; boundary/constitutive moments may
also be added to B when available. Redundant constraints must be removed by the
adapter; rank-deficient systems fail rather than receiving a regularization.

The reconstruction minimizes

    (s* - s_h)^T M (s* - s_h), subject to B s* = b.

Writing R=b-B s_h gives

    delta_s = M^-1 B^T (B M^-1 B^T)^-1 R.

Scaled Cholesky solves the small dense patch systems. Equilibrium validation
uses max_i |(Bs-b)_i| / (|b_i| + ||B_i||_1 ||s||_infinity), so homogeneous rows
are checked relative to the field scale without an absolute floor. Nonfinite
evaluations fail. These are patch solves,
not a dense replacement for a global PDE solver. Heat uses M=(k^-1 phi_i,phi_j).
Elasticity uses M=(C^-1 Phi_i,Phi_j), including both symmetric shear entries.
Prager–Synge then bounds conforming primal energy error by ||delta_s||_M,
plus the separately supplied data oscillation bound. No degree-robustness claim
is made for arbitrary adapter-supplied bases or quadratures.

Energy error is **not** substituted for a QoI error. A certified dual
representation supplies coefficient pairing weights w, a bound eta_z on the
unrepresented dual energy error, a known signed output correction c, and a
nonnegative bound R_J on all uncertain nonlinear remainder terms:

    eta_Q_eq = |delta_s . w + c| + ||delta_s||_M eta_z
               + osc (||w||_(M^-1) + eta_z) + R_J.

This follows by pairing with a dual field and applying Cauchy–Schwarz only to
the unresolved dual part. The caller must establish that w is such a dual
representation, not an arbitrary output vector. Zero eta_z/R_J must be supplied
explicitly; missing bounds fail. Data oscillation is a distinct term and zero
is justified in the polynomial manufactured examples.

DWR computes |R(z+ - I_h z+) + c| + R_J, retaining signed contributions before
taking the absolute value. Volume, face, boundary and algebraic residuals must
all be represented. If Galerkin orthogonality is unavailable, retain the coarse
adjoint residual too (equivalently pass the full enriched adjoint). Squared
basis/residual contributions are returned in input order; an adapter sums them
over its cell ownership before using them for marking.

A point maximum in 3D and an L2 stress trace are not bounded functionals of the
plain H1 energy space. A general adapter therefore needs a regularized or
stronger-space dual and a certified extremum/trace remainder. The module never
invents such a stability constant. The verification fields below lie in an
invariant extruded polynomial subspace, where these duals are finite and exact.
Their effectivity evidence is not certification of an arbitrary packaging case.

## Private background adapter

`private_adapter::Background` is the permitted temporary Cartesian interface.
A root box supports in-plane quadtree splits, thickness bisection and combined
octree splits. All touching closed cells, including edges/corners, satisfy
|delta level_xy|<=1 and |delta level_z|<=1. Balance closure has no exemption for
cut, sliver or inactive cells. Cell budget, identifier exhaustion, invalid
state, unresolved floating-point bisection, or recut failure rejects the entire
transaction. IDs are unique monotone keys, never reused; leaves sort by ID.
Missing/duplicate request/state IDs fail.

Every output leaf is recut by a callback after balance, including unchanged
leaves. An exact implicit axis-plane callback is included. Geometry fractions
are never interpolated. T, source, material fraction and all displacement
components are P0 cell averages over the whole background volume; refinement
injects the parent average into its children, conserving each volume integral.
`material_fraction` is transferred state and `cut_fraction` is recomputed
geometry. This adapter does not claim heat-capacity-weighted conservation,
conservative restriction/coarsening, a mixed material displacement trace, or
arbitrary-geometry clipping. M2 can replace it behind the callback/state
boundary without changing estimator or stop semantics. An interface FYI was
prepended to the mesh and architect handoff inboxes.

## Dimensionless stop

Owner ruling **Zhiwei 2026-12-02 15:26**: rho = eta / |Q_fine|.
Both Richardson GCI and Stern uncertainty use exactly |Q_fine|. There is
no characteristic floor, even for very small outputs. Zero or nonfinite
|Q_fine| fails closed with an explicit reason. `CharacteristicInput` remains
source compatible but does not enter any denominator. Tolerances remain
temperature rise 0.01, warpage PV 0.02 and traction L2 0.05.

The production stop requires all three DWR ratios and all three GCI/Stern
ratios to satisfy their tolerances. Missing tolerances, DWR estimates,
policies or RSS records fail closed. Effectivity and the equilibrated goal
product bound are diagnostic only (Zhiwei 2026-12-02 13:45); no reference
solution is required for production convergence. `verify_effectivity` remains
available for independent analytic/manufactured studies.

For the cut-cell package, traction is sqrt(integral_Gamma_r |t|^2), with
Gamma_r excluding points within the fixed physical radius
r = 0.25 * die thickness of every die edge and corner (including vertical
edges and top/bottom interface outlines). The prism axes and dimensions are
case inputs, independent of the background mesh. On die surfaces the retained
region is an inset rectangle, integrated by exact polygon clipping. On the
outside bottom/top layer interfaces, the removed region is a rounded
rectangle, decomposed into disjoint rectangles and quarter disks. Polygon/disk
intersection areas use Green's theorem, splitting edges at analytic circle
intersections and adding triangle or circular-sector areas. This integrates
the piecewise-constant projected traction exactly up to floating-point error,
without a cylinder tessellation or quadrature-resolution parameter. Both the
mechanical adjoint and its thermal-load derivative use the same retained
face measures. Full-interface force and moment about the die-footprint center
on the bottom interface are reported per level as diagnostics.

Effective h=N^(-1/3) uses control volumes for heat and actual free coefficients
for mechanics. Unequal-ratio p solves

    delta_coarse/delta_fine = r_fine^p (r_coarse^p-1)/(r_fine^p-1).

The positive root is bracketed inside the explicitly declared order range.
At least three monotone levels and an order in the declared theoretical
neighborhood give Fs=1.25; two levels or an out-of-neighborhood positive order
give Fs=3.0. Per solver-architect ruling §8.6 2026-12-02 17:58 (Stern et al.
2001), define eps_c=Q2-Q1, eps_f=Q3-Q2, R=eps_f/eps_c in the finest-last
three-level window. Monotone convergence (0<R<1) uses Richardson GCI; failure
to find a positive order in the declared range fails the door. Oscillation
(R<0) uses Stern U/|Q_fine|, U=(max(Q)-min(Q))/2. Divergence (R>=1) fails
with `divergent window (R>=1)` and returns no uncertainty estimate.
Differences with magnitude <=1e-14*|Q_fine| count as zero: both zero give
plateau value 0; fine-only zero uses the half range; coarse-only zero fails.
Nondecreasing grid counts fail.
Fine GCI is Fs |delta_fine|/[|Q_fine| (r_fine^p-1)].
Any recorded peak RSS above 15360 MiB returns a terminal failure; the caller
must stop refinement. Linux/macOS process peak RSS measurement is provided;
other platforms must supply a measured peak rather than assume zero. This
process measurement does not account for other MPI ranks: a distributed driver
must reduce the appropriate job peak before recording it.

## Independent verification

Tests derive all exact values from these unit-box fields, with k=mu=1,
nu=0 (E=2), absolute source power P=2 and predeclared expansion contrast 1:
legacy characteristics thermal=2, warpage=2 and traction=4 (unused by the
stop denominator). These are separate
manufactured heat/elasticity verification problems, not a coupled thermal
loading validation.

* Heat: T=1-(x-1/3)^2, f=2, T_ref=0. Exact maximum rise is 1.
* Elasticity: u=(0,0,g(x)), g=(x-1/3)^2(x-2/3)^2,
  f_z=-g'', sigma_xz=sigma_zx=g'. The field is symmetric about x=1/2;
  its least-squares plane has zero slope, so plane removal changes only a
  constant and exact warpage PV is g(0)-g(1/3)=4/81.
* The unit-area material interface is x=1/4, with equal elastic moduli and
  manufactured loading. Its traction norm is |g'(1/4)|=5/144.

A test-owned Galerkin assembly integrates the forcing with independent Gaussian
quadrature. The linear interpolant equals the analytic nodal values in this
invariant subspace. Separate constrained polynomial heat/stress patches use
only forcing, continuity and the essential-data constitutive mean, without
supplying exact flux coefficients. A test-owned Gaussian solver constructs the
mixed enriched adjoint B^T z=w; the production solver instead uses complementary
energy/Cholesky. Moving-extremum offsets are explicitly evaluated. The
polynomial enriched space contains the exact flux/stress, so both goal
estimators have analytic effectivity one, subject to arithmetic roundoff.

The common marking theta=1 is fixed before all MMS runs; it gives uniform bulk
refinement for a mesh-phase-independent analytic check, through the fixed
64, 512, 4096, 32768 and 262144 background-cell schedule. Selective directional refinement and unconditional 2:1
closure are tested separately. Mechanics has n_x-1 free coefficients in this
constrained anti-plane subspace (maximum 63), not invented full-3D DOF counts;
the prescribed d=3 GCI still applies and its conservative safety branch can be
used when the effective order differs from the predeclared order two.
The tests print scales, true errors, effectivities and measured RSS. Negative
tests cover missing tolerances/bounds, oscillation, nonpositive order, memory,
rank, indefinite metrics, conservation, recut rollback and invalid state.

Target-only verification with the production M2 builders (only these targets):

```sh
cmake -S solvers/adapt -B build-adapt -G Ninja -DCHIPCAE_WARNINGS_AS_ERRORS=ON
cmake --build build-adapt --target chipcae_test_adapt_marking chipcae_test_adapt_contracts chipcae_test_adapt_background chipcae_test_adapt_manufactured -j2
ctest --test-dir build-adapt -R '^adapt_' -j1 --output-on-failure
```

`cmake --build build-adapt --target chipcae_adapt_check -j2` performs the same
new-target build and serial verbose CTest run within a single queued slot.
Use the task's build-slot shims and memory guard when running these commands.

## References

* Prager–Synge (1947), *Approximations in Elasticity Based on the Concept of
  Function Space*, QAM 5:241–269, [doi:10.1090/qam/25902](https://doi.org/10.1090/qam/25902).
* Ern–Vohralik (2015), *Polynomial-degree-robust a posteriori estimates in a
  unified setting for conforming, nonconforming, discontinuous Galerkin, and
  mixed discretizations*, [doi:10.1137/130950100](https://doi.org/10.1137/130950100).
* Becker–Rannacher (2001), Acta Numerica 10:1–102,
  [doi:10.1017/S0962492901000010](https://doi.org/10.1017/S0962492901000010).
* Giles–Suli (2002), Acta Numerica 11:145–236,
  [author manuscript](https://people.maths.ox.ac.uk/~gilesm/files/acta02.pdf).
* Dorfler (1996), SINUM 33:1106–1124,
  [doi:10.1137/0733054](https://doi.org/10.1137/0733054).
* Roache (1998), *Verification of Codes and Calculations*, AIAA J. 36:696–702,
  [doi:10.2514/2.457](https://doi.org/10.2514/2.457).

The supplied historical reference headers were read for interface context only;
no source code or numerical output was copied from them or a Python prototype.


## Production recut adapter

`m2_recut.hpp` supplies `CutModel` and retained per-leaf `CutCell` data.
`Background::create/refine(..., CutModel)` calls the existing M2 plane, outline
and region builders; no private mesh implementation headers are included and no
M2 public contracts change. Refinement first finishes unconditional 2:1 closure,
then recuts every output leaf and installs geometry/state transactionally.
The compatibility `axis_plane_cut` now calls M2 too; it contains no analytic
fraction stand-in. P0 fields retain the documented whole-background conservation
semantics, while cut fractions are freshly integrated geometry.

This is an M3 adapter, not an assertion that M2 already exports an adaptive
forest. Leaf IDs identify retained one-parent CutLayerArrays; local M2 GIDs are
local to that leaf. Shared global face identities, hanging-face mechanics traces,
merged prism export and global material-interface AMR connectivity remain deferred.
The gap was registered in the mesh and architect handoff inboxes. The new oblique
half-space and concave L-outline test has analytic solid volumes 1/2 and 3/4,
respectively, and checks conservation, closure, fresh retained cuts and rollback.

`Background::from_tensor_grid` seeds deterministic roots from existing homogeneous
affine M2 HexMeshArrays. It rejects duplicate GIDs, overlapping boxes, invalid
connectivity, mismatched directional sizes and budget overflow, and recuts every
root. This provides a bounded starting mesh without claiming a new M2 AMR API.


## Cut-cell enriched heat maximum

The production temperature goal uses a primal and an adjoint on a separate
one-level uniform refinement of the current background, freshly recut and
agglomerated. The primal output remains the maximum on the current mesh.
The richer adjoint is the derivative at the richer primal's actual nodal
maximiser; an average over a moving ball is a different functional and must
not be substituted for this maximum. The legacy `heat_goal_estimate` remains
available for explicitly supplied linear (including averaged) functionals.

For the nonnested prolongation P (old nodal values at coincident vertices,
old cell projection elsewhere, prescribed boundary trace on fine essential
nodes), form
R = b_f - A_f P u_h. A_f includes VEM stabilisation and essential elimination.
The estimator sums R(z_f-Pz_h), the nonnested consistency term R(Pz_h), and
(Pu_h)(x_max,f)-max(u_h). The last term accounts for transfer and movement of
the maximiser. Omitting R(Pz_h) by assuming Galerkin orthogonality is invalid
on independently recut and agglomerated meshes. Source and Neumann sampling
defects are paired with the enriched dual using degree-two fan quadrature
over the original convex pieces and enhanced face traces. Contributions are
conservatively mapped back to parent material cells for Doerfler marking.

This is an unscaled two-level error estimate, not a guaranteed upper bound
on the continuum error. No saturation factor, exact solution or measured
effectivity enters the estimate or stop. MMS effectivity remains diagnostic,
including pre-asymptotic cancellation and moving-extremum behaviour.
`chipcae_cutcell_dwr_diagnostic` prints paired before/after tables at identical
meshes and a second adaptive sequence driven by the new estimator. The old
quadratic recovery has no silent fallback: undersampled or deficient patches
return an error. The diagnostic also prints its nonzero weight defects.

Constraint callbacks may close over arrays indexed by the original vertex IDs.
The dual never calls such a callback with new IDs: it transfers fixed values at
coincident nodes, interpolates prescribed edges linearly, and uses the enhanced
coarse-face projection at new face-interior nodes. This retains affine
material patches and the package/MMS constant essential data. For general
nonpolynomial essential data this estimates error with the prescribed discrete
boundary trace held fixed; boundary-data approximation needs a separate term.

Agglomeration caches incident face IDs and updates only the merged root's
statistics. Root selection, face summation, piece ordering, same-material
preference and the physical merge threshold are unchanged. This avoids a
whole-mesh face scan and aggregation after every small-piece merge.

Full-interface diagnostics orient normals out of the die on die interfaces,
and from smaller to larger material ID on other interfaces. Reversing a mesh
face's owner order and stored normal therefore leaves both F and M invariant.
CSR products recover multiplication error with FMA and summation error with
compensation; CG accumulates iterates in extended precision. This addresses
affine-field cancellation without changing the operator, tolerance, or true
residual check.

IC(0) is balanced with a small geometry-only coarse space: affine scalar
fields for heat, and rigid plus three Kirchhoff bending fields for mechanics.
This legacy low-level solver remains available for its verification clients;
the package uses the AMG path below.
Columns are A-orthonormalised with reorthogonalisation; only dependent
preconditioning columns are dropped. The SPD correction is
(I-ZZ^T A) B (I-AZZ^T)+ZZ^T, B=IC(0)^-1. It changes neither A nor the
physical solution space. A complete-basis five-point-stencil regression checks
that the correction is an exact inverse. Set CHIPCAE_CUTCELL_PCG_TRACE for
optional iteration diagnostics; convergence still requires the original true
residual criterion.

The package path uses in-tree smoothed-aggregation AMG with CG for k=1
heat, k=2 mechanics and their homogeneous adjoints. Fine-level strength uses
3x3 nodal blocks (partial blocks after essential elimination); coarse blocks
are the local rigid-mode bases. Aggregates grow through strong neighbours
to 32 blocks, with a stable ordering. Local reorthogonalized QR build the tentative prolongator from three translations
and three rotations. Vertex and edge DOFs use their vertex and midpoint;
face and cell mean moments use their area/volume centroids. These are exact
geometric mean points for every affine rigid field, including on merged cells.
Scalar heat and balance graphs use the constant near-nullspace.

One damped Jacobi interpolation smoothing step and Galerkin coarse matrices
form the hierarchy. Two forward Gauss-Seidel pre-sweeps are paired with two
reverse post-sweeps. Restriction is the transpose of prolongation and the
coarsest operator uses positive Cholesky (normally <=128 DOFs, hard cap 2000).
This symmetric V-cycle is SPD. Symmetric diagonal scaling is confined to the
preconditioner. The original CSR operator and true residual threshold remain
unchanged. CG retains an extended iterate and checks its compensated original
CSR residual against 8*2e-13; the iteration cap is 2000. Exhausting the cap
or the resource budget returns failure, with no direct fallback. Each solve
prints solver, iterations, true residual, setup/solve seconds, operator
complexity, levels and process peak MiB. Setup checks MemAvailable >=4 GiB.

Sparse direct LDL^T is an explicit `k2::Problem::verification_direct` opt-in
for small analytic verification (strip/patch/MMS). Its hard limit is 20000
DOFs. The package state always constructs an iterative problem, and its
adjoints inherit that policy. All default k=2 solves are iterative. The
in-tree solvers need no PETSc, hypre or other new dependency.

The real-geometry adapt loop defaults to k=2 mechanics with k=1 heat.
The k=2 state includes vertices, edge midpoints, face means and cell means;
transfer evaluates the old projected field at points and integrates moment
DOFs over retained pieces. The iterative solver uses the transferred warm
start. Matrices and energy projectors are retained for homogeneous adjoints.
`extended_values` is the authoritative retained iterate; `values` samples it
in double precision for output. No stop or tolerance is changed.

Warpage retains the top-vertex PV functional, with a top-face-area-weighted
plane integrated using the quadratic face traces. Interface traction uses
the affine projected stress, integrating its squared norm and its variation
through degree two over the same physical exclusion region. Polygon/circle
moments preserve the rotated die frame and the radius 0.25 * die thickness.
The thermal derivative uses the retained traction first moment.

Mechanical DWR uses the k=2 energy adjoint and a cubic least-squares recovery
on actual vertex and edge point DOFs in each vertex patch. Deficient patches
expand up to two more rings and then fail explicitly. The residual includes
body force plus divergence of the quadratic stress, face traction jumps,
true enhanced face traces and the VEM stabilization pairing. The thermal
chain uses exact face-mean dual divergence and the existing k=1 heat dual.
Mechanical and thermal absolute channel estimates are summed conservatively;
there is no reference solution or calibrated effectivity factor. This
recovery estimator is not a guaranteed continuum-error upper bound.
The temperature maximum continues to use its existing independent enriched
k=1 heat estimator. The strict stop, section 8.6 classification, noise floor
and all registered product thresholds are unchanged. A wall-time checkpoint
returns failure before launching a level predicted to exceed the run budget.

The direct-solved quadratic Timoshenko strip study covers nx=16/32/64
and 1/2/4 elements through each material (all nine combinations).
The paired curvature/analytic ratios are 0.999999534613, 0.999999999802,
and 0.999999999836. At nx64 with four elements/material, the sag is
-5.22905027847e-8 m versus analytic -5.22905027933e-8 m; true residual
6.55814e-15, factor 2,442,706 nonzeros, peak 139 MiB, total 8.34 s.

Target-only package diagnostics use the same production operators and QoIs:
`chipcae_cutcell_k2_uniform_L0` through `L3` report the uniform mechanics
sequence; `chipcae_cutcell_k2_uniform_warm_L1` freezes the thermal load to
compare cold and transferred starts. They also report top-plane normal-equation
and essential-constraint defects. `chipcae_cutcell_k2_uniform_size_L3` reports
mesh/DOF sizing only. Rotation diagnostics print excluded/remaining areas before
solving, so a solver failure cannot hide the geometric exclusion measurement.
The explicitly named `chipcae_cutcell_k2_rotation_geometry_L3_a0` and `a17`
targets measure geometry only; they make no mechanical convergence claim.
