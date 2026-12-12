# Product free-bilayer bending acceptance

未纳入 CI. This directory provides an end-to-end acceptance test. The owning
CLI declares the frozen [FEM/VEM product output contract 1.0](../../../apps/chipcae-solve/fem-vem-output-1.0.md)
in its existing linear diagnostic. The test requires that identifier for the
manifest, events and VTKHDF subset it consumes. Numerical behavior, shared
CMake, existing fixtures and CI configuration are unchanged.

The unchanged synthetic inputs in `../bimetal/data/` describe [0,1]² m,
two perfectly bonded 0.02 m layers: bottom E=100 GPa, alpha=5e-6/K;
top E=200 GPa, alpha=15e-6/K; both nu=0. Uniform cooling is 400→300 K.
Each run copies those inputs into its own automatically removed temporary
directory, validates the original geometry/material/load/constraint assertions,
and changes only physics to `fem_vem.solid`, linear preconditioner and mesh
resolution. The matching original rank profile is consumed unchanged.
Only existing CLI artifacts are read; no additional result files are written.

| Run | nx,ny,nz | min_elems_per_layer | ranks | preconditioner |
|---|---|---|---|---|
| A | 4,4,2 | 1 | 1 | boomeramg |
| B | 8,8,4 | 2 | 1 | boomeramg |
| C | 4,4,2 | 1 | 2 | boomeramg |
| D | 4,4,2 | 1 | 1 | gamg |

Timoshenko (1925), “Analysis of bi-metal thermostats”, JOSA 11:233–255,
gives kappa = 6(alpha2-alpha1) ΔT (1+m)² /
{h[3(1+m)²+(1+mn)(m²+1/(mn))]}, with m=t1/t2=1, n=E1/E2=0.5,
h=0.04 m. The denominator bracket is 16.5, so |kappa|=0.024/0.66.
For the uniform curvature surface w=kappa(x²+y²)/2 on the unit square,
removing the best-fit plane gives peak-to-valley |kappa|/4 = 1/110 m.
G0 checks every pair among this hand value, an independently evaluated closed
expression and `tools.vv.derive_cards.timoshenko`, relative tolerance 1e-12,
before any solve. Expectations never come from measured solver values.

G1 checks CLI success, contract and format versions, exact mesh counts, one
finite positive step-0 `warpage_pv` summary in metres with the contract's exact
order-2 method string, and exactly one `VEM_LINEAR` JSON LogLine selected via
the shared CAELOG1 decoder (record length/CRC validated): integer reason>0, finite rhs_norm>0,
finite residual_norm>=0, true residual ratio<=1e-7, requested/used PC equal
to the matrix entry. G2 requires A/B relative errors<=3%; G3 allows only
0.001 absolute relative-error plateau from A to B (observed order is diagnostic).
G4 requires |C-A|/A<=1e-8; G6 requires D error<=3% and |D-A|/A<=1e-6.
All four runs receive the same artifact, residual and displacement checks.
The 3%, 0.001 plateau and 1e-8 MPI gates follow the existing bimetal
acceptance. The 1e-7 true-residual gate is the product solver's existing
failure line. For G6, its fixed 1e-11 CG tolerance and anticipated condition
number of order 1e5 motivate the prescribed 1e-6 agreement gate; this is a
feasibility check, not a proved condition-number bound.

The product anchor selection is in
`apps/chipcae-solve/src/product_pipeline.hpp`, `product::problem`:
with no fixed boundaries, the sorted outer vertex set selects lexicographically
smallest A, the farthest B on A's positive-x edge at the same y/z, then C
maximizing the in-plane cross product at the same z. Strict improvement and
lexicographic iteration select C=(0,1,0) on this square, before (1,1,0).
It constrains A xyz, B yz and C z. Thus A=(0,0,0), B=(1,0,0), C=(0,1,0).
The exact fixture constraint is `{"rigid":"3-2-1"}` with no fixed boundary
or extra mechanical load; faces have natural zero traction. Plane removal
is postprocessing. G5 reads `VTKHDF/hex/Points` and `PointData/U`, requires
finite matching nonempty (N,3) arrays, and checks every matching duplicate
at coordinate atol=1e-14, rtol=0, displacement threshold 1e-12 m.
After coordinate deduplication, A must be the only fully zero point;
positive-axis B/C candidates must also be unique, as in the existing bimetal
test. No old FEM six-DOF event is assumed: evidence here is `VEM_LINEAR`
and the displacement artifact combined with inspected anchor selection.

The frozen I6 1.2 ruling was read from the external handoff's
`rulings/i6-result-subset-1.2.md` (status frozen, 2026-11-27). That ruling alone
does not specify all legacy product output details used here. The owning
module's output contract linked above freezes those details explicitly; its
identifier is separate from case/1.0, manifest schema_version and VTK Version.

Run with a Release build configured with tests, JSONCONS, MFEM with PETSc,
MPI and HDF5 enabled. PETSc must include hypre. For example, with dependency
prefixes provided by the environment and MFEM_DIR pointing to that MFEM.
The existing PieceUnion configuration requires MAIN_SOLVER and MAIN_SHA to
identify an independently built main reference (its tests are not run here).
Clang with an external OpenMP installation may also require explicit
OpenMP_CXX_FLAGS, OpenMP_CXX_LIB_NAMES and OpenMP_omp_LIBRARY cache values.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCHIPCAE_BUILD_TESTS=ON -DCHIPCAE_ENABLE_JSONCONS=ON \
  -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_HDF5=ON \
  -DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE="$MAIN_SOLVER" \
  -DCHIPCAE_REGION_UNION_COMPARISON_BASE="$MAIN_SHA"
cmake --build build --target chipcae_test_product_cli -j2
ctest --test-dir build -N -R '^bimetal_fem_vem_timoshenko$'
ctest --test-dir build -R '^bimetal_fem_vem_timoshenko$' -j1 --output-on-failure --no-tests=error
ctest --test-dir build -R '^(solve_product_cli|iotmc_thermo_mech_chain)$' -j1 --output-on-failure --no-tests=error
cmake --build build --target chipcae-solve -j2
ctest --test-dir build -R '^bimetal_timoshenko$' -j1 --output-on-failure --no-tests=error
```

G7 can be reproduced from the repository root with the following command.
The mutation changes only W_ref, so the expected failure is G0 reference
inconsistency before any CLI launch. Restoration is guaranteed by `finally`.

```bash
python3 - <<'PY'
from pathlib import Path
import subprocess

path = Path("tests/integration/bimetal_fem_vem/test_bimetal_fem_vem.py")
original = path.read_text()
expression = "W_ref = abs(timoshenko(100e9, .02, 5e-6, 200e9, .02, 15e-6, -100)) / 4"
assert original.count(expression) == 1
command = ["ctest", "--test-dir", "build", "-R", "^bimetal_fem_vem_timoshenko$",
           "-j1", "--output-on-failure", "--no-tests=error"]
try:
    path.write_text(original.replace(expression, expression + " * 10"))
    negative = subprocess.run(command)
    print(f"mutation exit={negative.returncode}")
    assert negative.returncode != 0
finally:
    path.write_text(original)
restored = subprocess.run(command)
print(f"restored exit={restored.returncode}")
assert restored.returncode == 0
PY
```

Registration requires the product CLI target and an MPI launcher. Missing
h5py/numpy returns 77 (CTest SKIP, not passing coverage). Missing/malformed
artifacts, launcher or solver failure and unavailable hypre fail normally.
No fallback PC or relaxed tolerance is allowed. A genuine numerical or cost
failure is BLOCKED evidence for follow-up; this card does not fix products.

Total wall time is measured with perf_counter and capped at 600 s; subprocess
timeouts use the remaining total budget. CTest timeout is 900 s. Each run
prints wall time and cumulative child high-water RSS from RUSAGE_CHILDREN,
limited to 1024 MiB (Linux KiB, macOS bytes; other platforms fail explicitly).
This cumulative high-water evidence is not an independently measured per-run
peak; MPI-launcher child accounting can vary. Commands, rc, stdout/stderr,
mesh, PC, reason, residual ratio, warpage and error are printed before gates.

This full-square fixture exercises product Hex27 Q2 bending. It does not
establish cut-prism VEM accuracy, nonconvex robustness, trace mapping,
nonuniform thermal coupling or large-board performance. Linux/macOS code
paths are supported; platform measurements below identify actual execution.

## Measured verification

2026-12-12, Linux, Release, Clang 19.1.7, baseline `d35818f3`, MFEM/PETSc
3.24.3 with hypre, MPI, HDF5 and JSONCONS. Kokkos was available for material
support, with the core Kokkos switch OFF; METIS partitioning was OFF
(unchanged serpentine fallback warnings). h5py 3.16.0 and numpy 2.5.5 were
imported, and the test executed without SKIP. All four CLI exits were zero;
all mesh counts, requested/used PCs and G5 anchors passed. 实测, first run:

| Run | W_h (m) | Relative error | True residual ratio | reason | Wall s | Cumulative child high-water MiB |
|---|---|---|---|---|---|---|
| A | 0.0090829278705058993 | 0.00087793424435083527 | 6.8173043790115822e-12 | 2 | 2.449345 | 66.105469 |
| B | 0.0090861870503752395 | 0.00051942445872341797 | 1.8682049477123077e-11 | 2 | 26.093004 | 349.746094 |
| C | 0.0090829278705058993 | 0.00087793424435083527 | 6.8173043790115822e-12 | 2 | 2.483991 | 349.746094 |
| D | 0.0090829278705301143 | 0.00087793424168718472 | 3.6320157232407343e-12 | 2 | 2.013186 | 349.746094 |

The exact acceptance command above exited 0 (1/1 passed, CTest 33.25 s;
script total 33.156512 s). Observed log2(e_A/e_B)=0.75719893920092585;
MPI relative difference=0; preconditioner relative difference=
2.6659911150226414e-12. RSS is cumulative across the child runs, so C/D's
reported 349.746094 MiB does not identify their individual peaks.

G7 used the documented mutation recipe and the same CTest command.
Mutation exit=8, 0/1 passed, 0.14 s; exact assertion:

```text
AssertionError: G0 reference mismatch: (0.09090909090909088, 0.009090909090909089, 0.00909090909090909), relative=8.9999999999999982
```

No CLI was launched during the mutation. This is the intended reference
self-check failure, not a missing product feature or compile typo.
Restored acceptance exited 0 (1/1 passed, CTest 33.25 s; script total
33.191545 s, cumulative child high-water maximum 350.089844 MiB), with
identical numerical results. The two named product regressions exited 0
(2/2 passed: solve_product_cli 9.33 s, iotmc_thermo_mech_chain 27.41 s).
The existing bimetal_timoshenko regression also exited 0 (1/1 passed,
11.24 s), after building its existing chipcae-solve target. No named
regression was absent or skipped.
macOS execution is 未执行. The full CTest suite is 未执行 under this task's
bounded-test instruction. 未纳入 CI; no CI coverage claim is made.

## Completion verification and deviations

A fresh Linux Release check of test commit `ee65c64b` on 2026-12-12
reconfigured the existing build successfully and rebuilt both CLI targets
(no work required). The same acceptance command passed normally in 32.98 s
(script 32.919811 s), failed the documented 10× mutation with exit 8 in
0.24 s at G0, and passed after `finally` restoration in 29.04 s
(script 28.985102 s). The exact mutation assertion is the one quoted above;
no solver command ran in that negative check. All numerical results in the
table were reproduced. Maximum cumulative child high-water RSS was
349.609375 MiB normally and 349.554688 MiB after restoration.
The fresh product regressions passed 2/2 (solve_product_cli 9.32 s,
iotmc_thermo_mech_chain 27.55 s); bimetal_timoshenko passed 1/1 in
11.51 s. No tests were absent or skipped. Registration properties, Python
syntax, the empty marker and reference restoration were checked again.
No C/C++ files changed, so clang-format is inapplicable; the pinned tool's
23.1.5 version was verified. `git diff --check` passed.

The supplied continuation described failing acceptance tests. Inspection
and fresh execution instead confirmed that the committed tests already
pass against the existing product, as this evidence-only brief expects.
No product implementation or assertion changes were needed. The frozen
ruling was obtained from the external handoff because the repository-local
path is absent; SHA256
`654dacb311f5759053ccf91ad03822da7a4a82b5f30ddad0e30e24820ce90bef`
matches the frozen I6 registry entry. These are the recorded deviations;
the four-file scope and all prescribed gates are unchanged. 未纳入 CI.
