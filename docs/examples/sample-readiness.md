# Sample readiness: schema, historical O2, current inputs, and S2

Schema validity, historical O2 restrictions, current sample readiness, and the
S2 cut demonstration are separate checks. A schema-valid input can still use
material models or mesh settings that the numerical backend cannot accept.
A successful uncut check does not replace cut-cell acceptance. The solver's
capabilities and dependencies are documented in
[the solver README](../../apps/chipcae-solve/README.md)
(`apps/chipcae-solve/README.md`).

## Schema validity and historical O2 restrictions

The shipped `schema/examples/fcbga_demo.case.json` illustrates schema-valid input.
It references `schema/examples/fcbga_demo.stack.json` and
`schema/examples/fcbga_demo.materials.json`; references resolve relative to
the containing case file, rather than the shell's working directory.

Historical O2 required constant isotropic thermoelastic materials with single-knot
E, nu, and alpha tables. For `elastic.table` and `thermal_expansion.table`,
single-knot means strictly `len(temperatures) == 1`; two or more nodes are
multi-knot, even if their property values happen to be equal. The checked-in FCBGA
stack references at least one library table with two or more temperature knots.
Schema validity alone did not establish O2 support.

The primary checkpoint report is unavailable for this update, so the historical
error attribution below has not been independently reverified here. Earlier
task notes attributed the original sample's `INPUT_INVALID/14` to multi-knot
temperature tables that did not meet the historical O2 single-knot restriction.
This remains an unverified historical attribution, not a newly confirmed result.

Those notes separately reported a later `max_ratio` failure after the temperature
tables were corrected: adjacent cell sizes exceeded the configured limit.
That later mesh error must not be presented as the original temperature-table
rejection or as evidence verifying its historical cause.
Inspect the mesh and layer discretization to understand that constraint. This
mesh constraint is separate from the temperature-table requirement. This guide
neither recommends a general `max_ratio` value nor validates any threshold;
changing it requires evidence for the intended mesh.

## Current sample readiness

The current loader accepts multi-knot linear E, nu, and alpha tables and evaluates
them at the mechanical reference temperature before assembly. One-node tables
remain constant; multi-node tables must satisfy the loader's ordering, size,
finiteness, and extrapolation checks. See the
[O3 sample notes](../../tests/solve/o3-sample-run.md)
(`tests/solve/o3-sample-run.md`). The presence of multi-knot tables alone does not
make today's FCBGA sample unsolvable. The solver README still states the historical
single-knot restriction and conflicts with the current loader and O3 notes;
updating that README is outside this task's scope.

Steady conduction requires positive `conductivity` in W/(m K).
The thermal sample `schema/examples/thermal.case.json` references the same FCBGA
stack and material library. Every referenced material now supplies positive,
illustrative conductivity in W/(m K). A material library lacking that property
would prevent a steady conduction solve; this historical or conditional limitation
does not describe the current referenced thermal materials. Their multi-knot
thermoelastic tables are not by themselves a current solve blocker.
The conductivity values are illustrative, not measured or vendor-qualified data;
adding them alone does not establish numerical solve readiness.

The public command template is

```sh
chipcae-solve --case case.json --profile profile.json --out run_dir
```

with case and profile replaced by suitable inputs. This is an interface description,
not a claim that the shipped FCBGA case has been numerically validated here.

## S2 cut demonstration

The packaged S2 cut demonstration uses a two-material bilayer with cut corners:
`examples/s2_solve/case.json`, `examples/s2_solve/profile.json`,
`examples/s2_solve/stack.json`, and `examples/s2_solve/materials.json`.
The case references its stack and materials relative to its own directory.
The material data are illustrative, not measured or vendor data.

The numerical backend requires JSONcons, yaml-cpp, MPI, HDF5 and PETSc-enabled
MFEM. Follow the solver README's build instructions and enable
`CHIPCAE_ENABLE_JSONCONS`, `CHIPCAE_ENABLE_MPI`, `CHIPCAE_ENABLE_HDF5` and
`CHIPCAE_ENABLE_MFEM`. A bare build provides validation and help but reports an
unavailable numerical backend. Material-point comparison tests additionally
require Kokkos; those tests are distinct from this demonstration.

From the repository root, use the existing public command:

```sh
chipcae-solve --case examples/s2_solve/case.json --profile examples/s2_solve/profile.json --out run-s2
```

Use a fresh, exclusive output directory for `run-s2`; repeated runs need a new
exclusive directory. Exercise these inputs where the required local resources
and numerical dependencies are available. Each MPI rank solves the complete
global problem, so memory grows with rank count; rank agreement does not show
distributed solver scalability.

This task's contract checks do not run a numerical solve. They check documented
command tokens, file references, material temperature-array structure and the
S2 single-knot column lengths. Physical explanations are reviewed manually.
These structural checks do not establish full schema validity, numerical
readiness, mandatory cut-cell acceptance, numerical accuracy, or performance.
