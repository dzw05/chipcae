# K1 / P1 acceptance

P1 in `solvers/fem` is still a placeholder. These tests exercise MFEM directly;
they do not claim to validate the future P1 solver implementation.

Default Ninja build needs no optional dependencies. `k1_background` and
`k1_cut` are Tier A. Schema tests are registered only with JSONCONS. HDF5
readback and MFEM tests are registered only with their existing switches.
Unless stated below, numerical test tolerances come from `mesh/background/thresholds/k1.json`.

`k1_coarse_eq_cap` checks automatic cap selection, exact default compatibility,
explicit levels, zero rejection, and direct selection. With HDF5 and JSONCONS,
`k1_coarse_eq_cap_preview` also checks CLI validation and unchanged JSON output;
MPI builds add a two-rank cap-selection case.

The MFEM elasticity test uses H1 order one, a multilayer multi-attribute
anisotropic tensor mesh, uniform positive Lamé constants, zero body load and
affine displacement on every exterior boundary. It checks displacement L2
and integrated symmetric-gradient relative errors <=1e-10. It runs at 1, 2 and 4 ranks with MPI; a serial variant is available without MPI. Each
case has far fewer than 50k cells and a 60-second CTest limit.

The MFEM cut-integral test checks >=1000 cut cells against an independent
analytic box/plane CDF and checks normal closure. It evaluates Jacobians
through ElementTransformation at reference coordinates [0,1]^3. EB weights
are already physical areas and must not be multiplied by the Jacobian.

CPU dependency job reproduction (requires MPI, Ninja, ccache, curl, tar):

```sh
tests/integration/mesh_p1/ci/build_deps_cpu.sh "$PWD/build-k1-deps/prefix"
cmake -S . -B build-k1-cpu -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$PWD/build-k1-deps/prefix" \
  -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_MFEM=ON \
  -DCHIPCAE_ENABLE_HYPRE=ON -DCHIPCAE_ENABLE_HDF5=ON \
  -DCHIPCAE_ENABLE_JSONCONS=ON -DCHIPCAE_WARNINGS_AS_ERRORS=ON
cmake --build build-k1-cpu --parallel 2
timeout 600 ctest --test-dir build-k1-cpu -LE gpu --timeout 60 --output-on-failure
```

The dependency prefix is local, versioned by script digest and cached.
Partitioning uses `chipcae::par::ColumnExtrudePartitioner`. HDF5 is built parallel because the
existing root dependency policy requires it when MPI is enabled.

Optional-dependency mesh tests (schema, MFEM, HDF5, MPI) run in the weekday
nightly workflow `.github/workflows/nightly-mesh-fulldep.yml`, not on every
PR. `k1_patch` and `k1_cut_mfem` also have 1/2/4-rank MPI cases when MPI is
on.

GPU CI stays disabled on PRs. On a provisioned CUDA machine run
`nightly/run_gpu.sh /absolute/path/to/cuda-mfem-prefix [BUILD_DIR]`. The
script configures and builds; it exits 77 when no GPU is present, and it
does not exit 0 just because a build is missing. `k1_patch_gpu` also skips
unless the hook sets `CHIPCAE_RUN_GPU`. No machine is provisioned.

Field inventory was checked against design v0.2
(https://cursor.com/canvas/store-cb1250dc-2b01-44d2-a2e6-225d0cab8b5b/82a66aed-852d-4f73-8340-72bdf38a23b7).
See `PATCHLOG.md` for must-fix work, K9 §3 rulings, the hypre 3.2.1
workaround, and remaining deviations. Units are SI; numbering is 0-based;
index types follow A1 (`Index`/`MaterialId`/`BodyId`). EB normals are
outward from the body. Preparation-stage arrays are replicated; the
solver later distributes them. `ActivationSet` is consumed read-only.

`mesh_digest_golden` runs preview directly without an MPI launcher. Its Python
oracle explicitly lists the nodes and hex connectivity for 1×1×1 and 2×1×1
meshes and packs the schema/README.md contract with `struct`/`hashlib`; it never
reads mesh arrays or calls the production hash implementation. Default CI enables
serial HDF5 and JSONCONS to run this test. `mesh_digest_mpi` holds `--levels 1`
fixed on a 6×1×1 mesh and compares direct execution with 2 and 3 MPI ranks.
It carries the `mesh;mpi;preview` labels and is also required explicitly with
`--no-tests=error` in the full-dependency workflow.

`k1_synth_board_sweep` covers five synthetic boards: `bga4` (four layers,
10×10 mm), `strip5to1` (six layers, 50×10 mm), `span100` (three layers,
100×100 mm), `layers15` (15 layers, 20×20 mm), and `graded` (two layers,
10×10 mm, reciprocal 1.5 grading). Each runs with (ranks, levels) of
(1,0), (1,1), and (2,0), with a second build for exact vector/report replay.
Both builds independently run the analytic checks and two-rank column ownership
checks, for 30 validated table builds.
Analytic input parameters determine total/per-layer volumes and cell thicknesses
(relative tolerance 1e-12), layer boundaries (1e-14), and layer counts.
Axes are strictly increasing with exact outline endpoints; GIDs and column
ownership are checked. Negative cases reject an interface size ratio of 8 at
limit 2 (and verify success at limit 10), and reject a 100-cell budget for
`span100`. The test prints per-option cells and elapsed milliseconds, total
time, and peak process RSS in MiB, with no RSS threshold. Its scope is the mesh
stage from stack to arrays; copper coverage, openings, import, and solving
belong to separate regression suites.

The sweep parameters are fixed below (lengths in mm; unspecified grading is 1):

| Board | Outline | Layer thicknesses | Minimum cells per layer | nx × ny |
| --- | --- | --- | --- | --- |
| `bga4` | 10 × 10 | .1, .4, .4, .1 | 1, 2, 2, 1 | 4 × 4 |
| `strip5to1` | 50 × 10 | .05, .05, .2, .2, .05, .05 | 1, 1, 2, 2, 1, 1 | 8 × 2 |
| `span100` | 100 × 100 | .8, .8, .4 | 4, 4, 2 | 4 × 4 |
| `layers15` | 20 × 20 | count × .01 | odd layers 2; even layers 10 | 6 × 6 |
| `graded` | 10 × 10 | 1, 1 | 4, 4 | 4 × 4 |

`graded` uses grading factors 1.5 and 1/1.5. Expected cell thickness is
`t/n` for uniform layers and `t*g^k*(g-1)/(g^n-1)` otherwise. The horizontal
column count comes from the returned x/y axes because hierarchy selection can
change it; the expected z count and per-layer counts use the input layer table.
The sweep retains the default `coarse_eq_cap`. Building `k1_background` also
builds `k1_synth_board_sweep`, so the explicit mesh CI target list supplies the
executable before running mesh-labelled tests. The wall-clock requirement is
at most 20 seconds; printed measurements include both builds and their checks.

`k1_thickness_levels` validates analytic synthetic boards A/B for P/2, P, 2P:
planning, the 0/2/1 visitor order, sorted reports, nested z nodes, fixed interfaces
and in-plane axes, exact production compatibility, counts/cost, and total/per-layer
volume conservation. It also checks automatic coarse-cap selection, both Polyset
and plain overloads, error propagation, false visitors, grading flags, independent
method/grid minima, checked count/budget arithmetic, and mutable visitor lifetime.
All-void stacks exercise both overloads with automatic and explicit levels, checking
zero retained cells, dense/void accounting, visitor order, and a finite zero cost ratio.
`k1_thickness_levels_cut` (JSONCONS) loads the existing ring/lid fixture and checks
analytic body volumes and exact cut-count ratios. Both use `mesh;tierA`, a
120-second CTest timeout, and a 60-second performance target. Building
`k1_background` builds the sequence executable as well. MPI sequence coverage,
GCI formulas, and apps integration belong to downstream work.

`k1_preview_thickness_levels` (HDF5 + JSONCONS) checks default event bytes and
key order, three thickness outputs and counts, opening-key placement, CLI errors,
invalid levels, and budget failure before production output.
It also checks both argument orders of the `--kz-min` conflict, canonical output
and event aliases, and event mirroring after a missing numeric argument. Its
explicit-level budget case requires zero padding, retains lv0 and its EB, and
expects the region-refined dense-grid guard's `HIERARCHY_INVALID` exit 4 before
lv2 or production output, following the revised preview brief.
