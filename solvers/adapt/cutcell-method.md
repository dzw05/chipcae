# Cut-cell adaptivity in M3

The `chipcae::adapt::cutcell` path has no optional solver dependency. Geometry is
an ordered collection of convex regions: the first region containing a point
supplies its positive material id; uncovered points are void. Cutting uses the
union of region planes, independently of region priority. Repeated plane splits
therefore preserve convex integration pieces even when adjacent pieces ultimately
have the same material.

## Background and topology

The seed tensor grid must contain each explicitly declared stack interface.
Embedded inclusion surfaces can remain cutting planes (for example, a die top
inside a mold layer). In-plane, thickness and octree refinements allocate fresh
monotone ids. Refinement and all induced face/edge/corner 2:1 balancing operate
on a candidate copy; a budget or precision failure leaves the original intact.

Leaf faces are tiled by face-neighbour intersections. Every axis edge receives
all vertices on its supporting line before clipping, including vertices introduced
by edge and corner neighbours. Plane intersections use lexicographically ordered
endpoints. Coordinate hashes use `1e-12 * domain_diagonal`; the stored coordinates
are the original computed points rather than quantised coordinates. Sorted vertex
sets identify shared polygons. Polygon orientation is outward from the first
owner; cell references carry its sign.

Small pieces merge only across same-material faces. The prospective union's
largest directional extent, divided by the largest constituent background-leaf
width in that direction, takes precedence. Equal extents within roundoff use
non-small neighbour, maximum total shared area, then stable piece order. This
prevents area-driven growth of thin cuts into long columns during refinement;
directional normalization preserves the intended thin-layer aspect ratio. For a union,
the denominator of its volume fraction is the sum of the volumes of its unique
background leaves. Interior union faces disappear; original convex pieces remain
available for geometry queries and integration. Isolated small material components
are retained and counted.

## Lowest-order VEM

Each polygon has an affine gradient projection derived from oriented boundary
edge integrals. Its constant is fixed by the polygon vertex mean. Integrating that
affine polynomial supplies the enhanced-space face integral, including polygons
with collinear hanging nodes. The divergence theorem then yields each nodal
basis function's cell gradient. The affine cell projection uses the cell vertex
mean and reproduces all linear functions.

The scalar consistency matrix is `k V D^T D`. Elasticity uses engineering shear
strains `[xx, yy, zz, 2xy, 2yz, 2xz]` and the isotropic constitutive matrix. Its
consistency matrix is `V B^T C B`. Both add `scale * (I-P)^T(I-P)`, with scale equal
to consistency trace divided by the local number of DOFs. The elastic projection
retains the full affine field, including rigid modes. Cellwise thermal loads are
`V B^T C [alpha DeltaT I]`. Essential conditions are eliminated before CSR assembly;
CG uses a Jacobi preconditioner and verifies the recomputed residual.

Vertices internal to an agglomerate remain as integration geometry but do not
become algebraic DOFs. Free-DOF counts therefore exclude those unused vertices as
well as constrained DOFs. Warm starts evaluate the old cell's affine projection
at new vertices, traversing the retained old background hierarchy and then testing its convex pieces. This is a steady
field interpolation; it does not claim conservation of transient energy or mass.

## Balance reconstruction

Face fluxes start from the average constitutive normal flux. Graph edge weights
are face area divided by its square-root length. Three scalar cell-graph solves
reconstruct elastic force components; one reconstructs heat flux. Essential faces
absorb corrections. Pure-Neumann connected components have one fixed graph gauge;
the remaining compatibility equation is checked explicitly. Reconstructed forces
are shared with opposite signs by adjacent cells. Cell power/force residuals and
elastic moment defects are reported separately. Moment equilibrium is diagnostic,
not imposed by a scalar graph solve.

No independent true solution enters these reconstructions. Analytic references
are restricted to verification tests. Direct polyhedral refinement remains an
explicit failure-returning interface; refinement acts on background leaves.

## Goals and DWR

Temperature rise uses the maximum active nodal temperature and its actual nodal
subgradient. Its enriched heat estimator solves on an independent one-level recut
hierarchy, retains the nonnested consistency, transfer/moving-maximum and data
quadrature corrections, and uses the enriched residual without an effectivity
factor. Top warpage removes a least-squares plane using exact surface integrals,
rather than equal vertex weights. Its load is the exact difference of point
evaluations at the current nodal extrema, composed with that same plane-removal
operator. This differentiates the reported PV and annihilates every affine plane;
there is no mesh-dependent averaging radius that changes the dual functional.
Tied extrema use the deterministic first extremum, a valid discrete subgradient.
Interface
traction is the surface L2 norm of the average total stress traction, with its
exact nodal linearisation at fixed cell temperature.

Homogeneous adjoints use the primal reduced matrix. Mechanical goals also supply
a heat-adjoint load through the thermal-strain coupling, including the explicit
temperature derivative of interface traction. On each vertex-sharing cell patch,
a pivoted and reorthogonalised quadratic least-squares fit supplies the enriched
adjoint. Rank-deficient patches fail explicitly. Residuals include cell sources,
interior constitutive flux/stress jumps and natural boundary defects. The discrete
adjoint face integral is evaluated using its enhanced face projection, rather
than the cell projection; these have distinct means on general hanging polygons. Total stress
contains the thermal-strain contribution, so its jump includes thermal face loads.
Local signed heat and mechanical residual contributions are added before taking
the absolute global estimate and squared local marking contributions.

Degree-two triangle/tetrahedron rules integrate these quadratic weights exactly.
Tetrahedra are formed inside the retained convex pieces; no centroid-star-shaped
assumption is made about an agglomerate. Analytic MMS errors are diagnostic and
never supplied to production estimators.


## Production loop

`run_loop` requires explicit tolerances and GCI policies. Each level solves heat,
evaluates its affine temperature at cell centroids for thermal strain, solves
mechanics, reconstructs face balances, and solves the goal adjoints. The union
marking measure first normalises each goal's squared DWR contributions, then
weights that distribution by the square of its relative demand
`max(rho_Q, GCI_Q or Stern_Q) / tol_Q`. Before a cross-check is available its
contribution is zero, leaving `rho_Q / tol_Q`. The independent cross-check keeps
a failing goal active even if its DWR estimate is small. A common rescaling of
all demands prevents overflow without changing the marked set. The strict-|Q|
stop and its tolerances are untouched. An agglomerate distributes its contribution
over its unique background leaf ids;
existing Doerfler marking uses theta 0.5. Marked leaves undergo octree refinement,
corner-inclusive balancing, shared-polygon reconstruction, recutting and merging.
Both fields transfer through the old octree before the next solve.

The existing stop function receives actual cell counts for heat and free-DOF
counts for both mechanical goals, exact absolute QoI scales, DWR estimates and measured
process peak RSS. It decides convergence using the unchanged tolerances and its
GCI/Stern policy. There is no analytic-reference input to this loop. Missing
policies, mesh/solver/transfer failures, a memory violation or an unconverged level
cap return failure. Per-level callbacks retain the numerical table even on failure.

The thin-stack adjoints expose cancellation in stiffness row products. Extended
precision accumulation in CSR multiplication allows the same PCG residual target
to be met without changing acceptance tolerances or estimator values.

### Warpage diagnosis

The optional loop observer exposes the current extrema, area-fit plane and proposed
marked leaves without changing the reported QoIs or stop policy. The
`chipcae_cutcell_warp_uniform0` through `uniform3`, `chipcae_cutcell_warp_merge` and
`chipcae_cutcell_warp_adaptive` build targets run separate studies. Coordinates in
these diagnostic tables are millimetres translated to the box `[0,10]^2`;
displacements remain metres. Local `h` is the smallest touching background leaf's
volume-equivalent size; the three directional lengths are also reported. Marking
fractions count closed-leaf contact with the top, any lateral side, and any of the
eight die corners. Terminal levels are observed with no refinement requests.

Uniform studies solve only the coupled primal fields, without a DWR mesh. The
merge study holds the background fixed and compares both thresholds, and tests
actual coarse-to-fine field transfer as a warm start with the mechanical thermal
load frozen. Both true algebraic residuals and the maximum nodal difference are
printed. Boundary profiles report every active top-side vertex after the same
area-weighted plane removal as the gated functional. Each study checks available
memory before starting; the adaptive diagnostic also checks between levels and
has a short-run ceiling. A fourth uniform split should only be attempted if its
predicted peak fits the study's 4 GiB bound.

Warpage regressions independently check `J'(u)u = J(u)` and a centred nodal
finite difference on a cut/merged/hanging mesh. Goal marking is also tested with
disjoint goal supports: a goal above tolerance drives refinement while goals far
below tolerance do not consume the marking budget. These are method checks; no
package reference value or acceptance tolerance is fitted.

The k=1 package remains a fail-closed convergence experiment. Under the
solver-architect ruling §8.6 (2026-12-02 17:58), a small DWR ratio cannot
justify stopping when the finest window is divergent or has no Richardson
root in the declared range. Reaching the fixed level cap is a failure; it
is not evidence of mesh independence. Fixed directional-refinement and
analytic strip studies are required before attributing the observed bending
drift to adaptivity or selecting a higher-order element.

`chipcae_diag_cutcell_locking` isolates the fixed-mesh effects: thickness
bisection versus in-plane splits, two radius-0.5-mm corner grades, aligned
versus rotated die, and merge thresholds at uniform L3. It also freezes
DeltaT uniformly for a mechanics-only comparison. The analytic bilayer strip
uses plane strain with nu=0, and derives Timoshenko curvature from axial
force and moment equilibrium (1925, DOI 10.1364/JOSA.11.000233). Curvature
and tilt-free mid-length sag are measured away from ends. Coarse in-plane
meshes remain too stiff as thickness is refined, motivating quadratic VEM.
Every solve retains the original algebraic tolerance and reports a failure
when that tolerance cannot be reached.

## Quadratic verification solver

`cutcell/vem2.hpp` starts an independent conforming k=2 path, following the
enhanced spaces in Beirao da Veiga, Dassi and Russo (2017),
[sections 2.3-2.5](https://arxiv.org/abs/1703.02882). Its DOFs are shared
vertex values, edge midpoint values, face means and cell means. Polygon
H1 projectors recover the moments required by the polyhedral P2 projector.
The scalar stiffness uses polynomial consistency and a projected dofi-dofi
stabilization. Body and Neumann data are integrated against the enhanced
polynomial moments; prescribed moments are integrated averages. The scalar
projector is verified on cut, merged and hanging cells, followed by a cubic
cut MMS with the theoretical third/second L2/H1 orders. Higher-degree
quadrature uses signed fans of the original convex pieces; no star-shaped
agglomerate assumption is made. This verification API leaves the existing
k=1 product loop and its fail-closed stop unchanged.

The vector solver uses a separate P2 elastic energy projector. Integration
by parts computes its stress-traction face terms and constant stress
divergence from the enhanced traces and cell means. Mean displacement and
mean infinitesimal rotation fix its six rigid modes in a local augmented
system. Thermal loading uses the exact mean face traces of constant cell
thermal stress. It shares the scalar conforming DOFs and the original PCG
tolerance, with no change to k=1 assembly. Independent elastic quadratic
patches include body loading, thermal strain and analytic cut-face traction.
The scalar and elastic cut MMS tests require both nodal and projected L2
orders >=2.7 and H1 order >=1.8 (r2 item 4); fixed interior point QoI orders
are reported without fitting an acceptance threshold.

The coarsest long-strip k=2 result recovers the analytic curvature while
k=1 remains too stiff. Finer k=2 strip solves can exhaust PCG at the original
algebraic tolerance; these failures are reported, never accepted as solutions.
The k=2 work is an element verification milestone. Quadratic transfer,
QoI adjoints/DWR, and integration into the package adaptation loop remain
future work, so the failing k=1 package gate still applies.

The affine thermal load and its transpose use the same enhanced trace moments:
`ca * (integral_boundary T v.n - integral_cell grad(T).v)`. The private
`thermal_goal_load` retains both terms and rejects material-mixed retained cells.
The mechanical dual is recovered from P2 to P3 on vertex patches; the thermal
dual is recovered from P1 to P2. The thermal residual includes the identical
VEM stabilization used by the primal assembly. Local absolute thermal and
mechanical residual contributions are added before squaring for the existing
Dörfler marker; global channel estimates also sum local absolute contributions.
The per-level trace reports the two channel estimates and their thermal fraction.
A nonzero recovered thermal weight, rather than same-space Galerkin residual
contraction, supplies the enrichment. This estimator construction alone does
not certify convergence of the registered package QoIs; the unchanged stop
checks provide that decision.

Local scalar P2 projection eliminates the constant mean constraint and factors
the positive H1 block with diagonally equilibrated Cholesky. This is an
implicit H1 orthonormal basis; stored coefficients retain the original
centred, directionally scaled monomial convention. Elasticity retains its
six mean displacement/rotation constraints. Its polynomial coordinates are
six exact rigid fields plus 24 pure constant/linear strain fields. The
kinematic identity H_i,jk=epsilon_ij,k+epsilon_ik,j-epsilon_jk,i constructs
the quadratic fields without subtracting large shear terms during strain
evaluation. Elastic energy normalization precedes equilibrated, pivoted,
twice-orthogonalised QR instead of Gauss-Jordan. The normalized rank guard
remains 1e-13. A near-identity polynomial coordinate solve enforces the exact
algebraic identity Pi D=I after quadrature roundoff; the original local
consistency checks also run before this correction, so a broken map is not
accepted by normalization. Matrix products accumulate in extended precision.
The strip diagnostic independently checks closed-form rectangular face/cell
moments against quadrature, and reports the analytic-DOF CSR residual both
raw and normalized by eps*||K||_F*||u||_2/||f||_2.

The private fine-operator option retains local symmetric upper triangles and
eliminated local indices instead of assembling a global P2 CSR. Multiplication
scatters each local symmetric action in extended precision. The true residual
subtracts the original load before conversion to double. Coarse k1 injection,
Galerkin assembly and the existing six-mode SA-AMG remain assembled; fine
Chebyshev uses diagonal and l1 norms accumulated from cell contributions.
A temporary accumulator forms one assembled row at a time for its l1 norm,
including inter-cell cancellation, then discards that row. The mechanical
adjoint shares the primal System and its private storage owner. Missing or
malformed cell operators fail closed. Public headers and installed types are
unchanged. Private ownership uses a typed shared_ptr deleter retaining both
the original auxiliary vertex space and cell storage, without a global map.

A diagnostic on-demand variant retains polynomial energy matrices and rebuilds
local stiffness with the same arithmetic as the assembled path. Its setup
briefly caches cell upper triangles to compute exact l1 norms, releasing them
before iteration. The uniform diagnostic selects explicit private options via
CHIPCAE_CUTCELL_FINE_OPERATOR=CELLPACKED or RECOMPUTED; this does not override
the product default. Option values are compared without ASCII case sensitivity;
the environment variable name remains uppercase. Peak RSS includes setup transients and allocator overhead;
printed container-capacity byte counts describe payload components, not an
additive operating-system RSS decomposition. The default source constant is
changed only after the specified uniform L2 wall-time criterion passes.

The measured r6e uniform L2 CellPacked wall time is 241.8144377 s versus the
220.2 s switching limit, so the product default remains Assembled and packed
storage is an explicit private option. Peak RSS is 358 MiB (4767.041386
bytes/DOF); the approximate 3 KB/DOF target is not met. The prescribed wall
rule stops further performance trials, including L3. The current acceptance
fixture has equal iteration counts; uniform packed L2 uses 110 iterations
versus the r6d assembled baseline's 102, without a same-source assembled L2
rerun after the mandatory stop. Detailed qualifications and all measured
acceptance failures are recorded in the external r6e results.

The package k1 MMS uses the registered three-material cut/merged geometry.
With t=z/0.0012, T=1+5t/12-2t^2/3+t^3/3 has derivative
(t-1/2)(t-5/6)/0.0012. Thus normal heat flux is zero on both horizontal
material interfaces; all remaining interfaces are vertical. Temperature and
normal conductivity-weighted gradients are continuous without an interface
source. The volume source is -k(2t-4/3)/0.0012^2, and exterior Dirichlet data
are exact. Errors integrate the actual affine projection and its gradient
with the degree-7 rule, against the analytic cubic. This checks absolute
L2/H1 errors without a relative-error denominator. Shape diagnostics use the
cell/background-volume ratio and axis-aligned bounding-box aspect ratio.
The default test runs L0-L2; the separate diagnostic target adds L3 after
an external available-memory check and L2 peak extrapolation.

The heat package diagnostic compares uniform refinement, heat-maximum DWR
marking alone, and the existing coupled loop. Theta integrates the k1 affine
projection exactly as sum(volume*alpha*E/(1-2nu)*(T(centroid)-Tref)). Its
window classifier invokes the unchanged check_stop, but its DWR error is
unmeasured: a window classification is not an estimator certification.
Uniform thermal DWR is likewise unmeasured. The coupled diagnostic records
marking history and reports the product door as RED when the loop fails its
unchanged convergence policy; diagnostic exit zero only means a sequence
was measured successfully.
The additional zero-upper-material MMS uses T=(1/2-t)^2 below the stack
interface and zero in both upper materials. Its temperature and normal
flux are continuous at the interface. Both cases check the analytic flux
jump on every material face and report absolute errors, so a zero exact
material norm never enters a denominator.

The package k2 MMS uses the same registered mesh and physical materials.
Its exact displacement is a fixed vector times a global cubic in scaled
physical coordinates. The prescribed affine temperature is evaluated by
the existing thermal load operator at quadrature points. Body force is
computed independently from -div(C epsilon(u)-alpha*3K*DeltaT*I).
Displacement is continuous; its exact total-traction jump is an explicit
interface surface source. A private MMS-only entry point adds that source
to the existing quadratic face-projection RHS before the ordinary AMG solve.
The public problem/header and the ordinary boundary/default paths are
unchanged. This avoids two successive AMG solves for interface loading.

The energy normalization used by the elastic strain basis rejects zero,
negative, infinite and NaN energies before sqrt/division; positive finite
energy retains exactly the original arithmetic. The new MMS exercises this
private normalization, including energy4 -> amplitude1/2. This defensive
condition is not evidence that an invalid energy caused the real package's
convergence failure.

The standalone mechanics diagnostic prescribes DeltaT=2+200x-100y+2000z
pointwise, with no heat solve. It obtains the existing quadratic mechanical
DWR residual through a private forwarding function and marks only the warp
mechanical channel using the unchanged goal_marking/Doerfler. Adaptive warm
starts use the existing octree field transfer; temperature is evaluated anew
analytically. Traction windows are reported with an unmeasured estimator,
so their window classification alone cannot certify a traction error door.

The package MMS also has standalone local-projection and geometry diagnostics.
They compare analytic cubic DOFs through the actual scalar/elastic projectors,
check quadratic reproduction, and integrate the cubic's exact local Taylor
remainder. They do not claim a global solve acceptance. The original merge
selection failed the L2-to-L3 Taylor-order regression (1.061 versus 2.7); the
compact-union selection gives 3.111 without changing the field, geometry,
material parameters, merge fraction, or order threshold. Full mechanics MMS
acceptance remains a separate solve and error-order check.

The coupled diagnostic audits the actual heat geometry, mechanical local
operator vertex IDs, and affine temperature coefficients. A private observer
on the existing loop retains a geometry snapshot only during diagnostic
solves; the public loop signature is unchanged. Temperature differences are
integrated with the same degree-seven rule, reporting both total-temperature
and temperature-rise norms. Uniform QoI windows label unmeasured estimators
and cannot certify an overall error door.

The heat residual probe compares its enrichment correction against the scalar
stabilization matrix used by assembly, with a manufactured nonquadratic dual.
The retained-piece heat projection diagnostic is shared with frozen replay;
it compares centroid and consistent integrals and integrates its L2 transfer
difference. Zero source integrals use an absolute conservation difference,
retaining the existing assertion threshold and avoiding division by zero.
The optional heat coverage control unions existing DWR marks with hotspot
leaves only inside the diagnostic; it does not change production marking.

The memory diagnostic alone replaces global C++ new/delete, including aligned,
array, sized and nothrow forms, using portable malloc storage. Each allocation
retains its actual requested size and the active private ownership category;
deallocation subtracts the same size. Known header/alignment provision is
counted in Other and printed separately. Calibration checks vector capacity
bytes and balanced/aligned lifetimes; a live-system oracle checks CSR and
cell-operator capacities against their categories.

The ledger records simultaneous allocation-category snapshots when a sampled
RSS HWM increases, and a separate maximum-live-allocation snapshot. Independent
category maxima are non-additive. RSS uses the existing MiB-quantized platform
reader, sampled on new allocation maxima, large allocations/frees and their
post-initialization free event. Classification percentages refer to tracked
capacity. The signed RSS-minus-capacity reconciliation is separate: unused
capacity and non-C++/arena/code/stack residency cannot be uniquely separated
from these counters, and no physical resident split is inferred from it.

Paired L2 memory runs use the original forward benchmark. The last completed
gate mesh replays its final transfer transition, releases prior primal systems
before assembly, and measures all coupled DWR channels. Its output identifies
the omitted earlier allocator history. A separate full-DWR L2 workload is
available subject to the diagnostic time budget. Performance measurements use
the ordinary allocator rather than this counting executable.

The apply diagnostic times the native CG-direction CSR kernel and the native
cached CellPacked fine action, with one warmup and 25 measured applications.
The compensated CSR product remains the independent algebraic reference.
Repeated applications must be deterministic; the alternative phase probe
must agree with the native product to relative infinity error 1e-12.

CellPacked's production loop fuses local multiplication with global scatter.
The diagnostic also gathers a local vector, multiplies the same stored upper
triangle into a local accumulator, and scatters once per local DOF. Timings of
these explicit phases describe this equivalent diagnostic kernel, not an
exact partition of the original fused kernel. Validation, initialization,
conversion and timer overhead are reported separately. No production apply
or preconditioner algorithm is changed. The cached path recomputes neither
stiffness nor smoother diagonal/L1 data per application; a separate fine-action
constructor timing includes its one-time diagonal, L1 and coarse construction.

Logical read/write counts follow source-level accesses, and the operator-stream
lower estimate reads stored values/indices and vectors once. Neither measures
DRAM traffic or accounts for cache hits. Their bandwidths are compared with a
single-thread two-array copy benchmark (256 MiB per array). Forward wall time
and RSS are captured before the diagnostic action, probes and copy buffers.
The copy benchmark's larger process high-water mark is printed separately.

A regular candidate is a single retained piece, eight distinct axis-aligned
box corners, six quadrilateral axis-normal faces and full background volume.
Candidate sharing groups use material and three widths; their storage estimate
is a plan, not a measured RSS reduction. General polyhedral VEM has no tensor
product basis for sum factorization. A future shared reference VEM operator
requires an exact geometry/DOF permutation check, material matching and uniform
scale h^(d-2); exceptional cells retain their own operators. The present change
implements diagnostics only, retains Assembled as default and adds no parallel
cell coloring or SharedRegular backend.

Measured r6f native forward L2 results (Linux, one thread, ordinary allocator,
2,544 registered-package cells and 79,107 mechanical free DOFs):

| Backend | Peak MiB before profiling/copy | Forward seconds | Iterations | Median native apply ms, 25 samples |
| --- | ---: | ---: | ---: | ---: |
| Assembled | 794 | 153.763789 | 121 | 28.047104 |
| CellPacked | 348 | 240.987984 | 126 | 57.439646 |

CellPacked meets the 809 MiB peak requirement but exceeds the fixed 220.2 s
default-switch wall limit. Its 4,612.80 bytes/DOF also exceeds the 3,000-byte
memory target. Assembled remains the default. The separately executed L2
comparison gives Kx relative infinity difference 9.81e-17 and QoI relative
difference 3.98e-12. The existing packed iteration difference is five;
SharedRegular's optional difference-at-most-two gate is unmeasured.

The equivalent phase probe takes 59.065243 ms median: local GEMV 57.020955 ms,
gather/scatter 1.051676 ms, recompute zero, and other/timer work 0.952596 ms.
These independent phase medians describe that probe, not the native fused
loop. The native logical access model is 1,192,117,912 bytes/apply versus
409,996,160 for CSR. Operator-stream lower bandwidths are 1.656 versus
9.783 GB/s, with corresponding copy references 25.728 and 27.623 GB/s.
These models exclude cache residency and do not prove a DRAM bottleneck.

There are 1,252 regular candidates (49.21%), with three material groups at
widths (0.000625, 0.000625, 0.00015) m. Sharing their upper operators would
reduce that capacity from 33,263,136 to 79,704 bytes, a planned 31.646 MiB
reduction; no RSS saving or new backend performance is claimed. Long-double
local accumulation and repeated unassembled contributions remain work to
address. A shared operator alone does not remove retained projectors or AMG.
