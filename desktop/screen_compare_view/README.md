Internal screen_compare_view/1 preview
======================================

The screen_compare_view library provides CompareView in namespace
chipcae::desktop::screen_compare_v1. Link that target from add_subdirectory,
or configure this leaf standalone. No screen/1 or product registration is added.
Initialize QSurfaceFormat with QVTKOpenGLNativeWidget::defaultFormat before QApplication.

setModel accepts the small synthetic JSON display model documented by fixtures.
It validates before replacing widgets and state; rejected inputs preserve the previous
snapshot. Identical input is idempotent. Changing content under the currently bound
pair of result identities is a conflict; use a new component for a distinct binding.
Labels retain provided display strings without temperature conversion or inference.
The table includes provided die identities and a separately marked neighbor identity;
the latter does not imply that geometry for that neighbor was supplied.
Missing mesh, same-side point and evidence states remain independent.
Qualification and improvement conclusions are hidden; eligible always remains false.

bindField retains a VTK data-set reference without JSON exchange or copying. The
caller must keep the data immutable for the entire binding lifetime, including its
scalar arrays. Point scalars and the exact bound result identity are required.
Rebinding a different object is rejected. Mapper, actor, renderer and scalar bar are
real VTK objects; an explicit model scale controls both LUT and mapper ranges.
Without an explicit scale no inferred thermal scale is displayed. locate accepts
only the complete stored probe object, forwards its side records to both ports and
sets both camera focal points to its engineering coordinate. selectBaseline changes
only the supplied baseline key, retaining selection and left/right result provenance.
No solve or submit entry exists. Future product wiring must bind confirmed preview_sha256.

Reproduction (provide a compatible Qt6 / VTK 9.7.x desktop SDK):

```
cmake -S desktop/screen_compare_view -B build/c1218-desktop-compare -DCMAKE_BUILD_TYPE=Release -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_SDK_PREFIX=<sdk>
cmake --build build/c1218-desktop-compare -j2
ctest --test-dir build/c1218-desktop-compare --output-on-failure --no-tests=error
```

Dependencies and Xvfb are required and missing dependencies fail configuration.
The host must enable_testing when using add_subdirectory. Fixtures are synthetic;
regenerate inputs with fixtures/generate_synthetic.py. Expected files are independent
handwritten vectors and are never regenerated from component output. Test metrics
and failure logs reside in the build directory; leaf RSS is not the complete-process
resource gate. There is no separate performance workload in this leaf; acceptance
wall time and RSS are observations, not a performance certification.

Neighbor-die basis (S4b, architect-signed definition)
-----------------------------------------------------
selectNeighborDie (NeighborDie.hpp) picks, from the B (candidate) assembly only, the die
whose closed box has the smallest 3D Euclidean distance to the die owning the c_B cell,
using the raw box bounds from the assembly file (never mesh cells, centroids, temperatures
or the A' assembly). The selector aligns binary64 coordinates to a common power
of two and compares squared gaps exactly using integers, without a tolerance.
For exact ties it picks the first die_id in byte order and lists the others in ties.
Before display conversion, the selector compares the exact minimum squared gap
with the square of the largest finite binary64 value M, in the same units.
The limit is inclusive. A minimum above M gives unavailable even if rounding
would display M. More distant candidates outside the range do not affect this check.
A representable minimum gives ok. A peak outside a die gives not-in-die, and a
die with no other die gives single-die. Missing ownership, labels or geometry,
invalid boxes and nonfinite display results also give unavailable. In that state
a reason is required, with no neighbor, null gap_m and empty ties.
setModel accepts the optional frozen neighbor_basis object
{rule, gap_m, ties, status, reason} and rejects any other key,
any other rule, a neighbor identity when status is not ok, or ties that violate byte order.
The neighbor row stays identity only; existing fixtures are unchanged.

Plan deviations and remaining evidence
-------------------------------------
The established RED driver's QJsonObject entry is retained rather than replacing it
with a new CompareModel signature. Model validation, port declaration and VTK adapter
are contained in CompareView.hpp / CompareView.cpp rather than separate planned files.
No frozen digest format is claimed for this synthetic display schema. No D comparison
object exists at the inspected integration point: a real D adapter, full contract
digest validation, real board data, original checker, signed tolerances, large-field
resource validation and complete product wiring remain UNVERIFIED. These require
versioned upstream types and accepted SHA/signatures before connection. Conflicting
or missing engineering evidence must retain original values, source and owner and
be referred to Zhiwei; this component cannot certify or release formal comparison.
