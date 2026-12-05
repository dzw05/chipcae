# CI, performance gate, and hosted-minute budget

Linux only. There is no macOS or Windows job.

The project requires CMake 3.28 or higher for the cross-directory test property APIs used by Open MPI test protection.

The hosted budget for this private repository is **1,500 minutes per month**. GitHub's Free plan includes 2,000 minutes; the remaining 500 minutes are headroom and are not part of this budget. The estimate below is the planning number for chipcae. It is not a GitHub invoice.

Repository settings (branch protection, variables, secrets) are not changed by the workflows. Names to set by hand are listed below.

## What runs where

| Workflow | When | Runner | Blocks a merge? |
| --- | --- | --- | --- |
| `CI / ci-ok` | After lint, default, all seven mandatory coverage gates, clang, mesh and desktop (including skipped builds) | `ubuntu-latest` | Yes. This is the only hard gate (ADR-0006); successful execution requires a same-run/attempt JUnit comparison across all eight jobs |
| `CI / Lint` | Pull request (`opened`, `synchronize`, `reopened`, `ready_for_review`), including drafts, and push to `main` | Always `ubuntu-latest` | Yes, through `ci-ok`; only success passes |
| `CI / Build and test` | Non-draft code pull request from this repository, and a push to `main` that changes code | `vars.TIER_A_RUNNER` or `ubuntu-latest` | Yes, through `ci-ok`; must succeed or skip together with `PETSc FVM gate` |
| `CI / PETSc FVM gate` | Same condition as `Build and test`, including successful lint and the non-fork restriction | Literal `ubuntu-latest`, CPU only, 90-minute timeout | Yes, through `ci-ok`; exactly seven FVM tests must run and pass |
| `CI / Build clang -Werror` | Non-draft code pull request from the same repository, and a push to `main` that changes code | Same as `Build and test`: `vars.TIER_A_RUNNER` or `ubuntu-latest` | Yes, through `ci-ok`; success or skipped passes, failure or cancellation fails |
| `Tier B and nightly / Nightly clang build` | 18:00 UTC daily, or manual dispatch; skipped if main had no commits in 24h | `ubuntu-latest` | No |
| `Tier B and nightly / Nightly CUDA compile` | Same nightly schedule; skipped if main had no commits in 24h. `nvcc -c` only, the object is not run. Kept until the Kokkos CUDA job's first green run | `ubuntu-latest` | No |
| `Nightly MPI and CUDA Kokkos / Nightly MPI communication` | 18:00 UTC Sunday–Thursday (`0 18 * * 0-4`), or manual dispatch; skipped if main had no commits in 24h. Real `mpirun -np 2` and `-np 4` allreduce tests | `ubuntu-latest` | No |
| `Nightly MPI and CUDA Kokkos / Nightly CUDA Kokkos core compile` | Same weekday schedule, skipped if main had no commits in 24h. Compile-only with Kokkos CUDA 12.6 (`nvcc` from NVIDIA's apt repo); binaries are not run. Timeout 40 minutes. First run is the verification (no local nvcc) | `ubuntu-latest` | No |
| `Nightly mesh full dependencies / mesh-full` | 18:00 UTC Sunday–Thursday (`0 18 * * 0-4`), or manual dispatch. Runs only when `schema/`, `mesh/`, `core/`, or the mesh dependency pins changed since the last success, unless `force` or `rebuild_deps` is set. Full METIS/hypre/HDF5/jsoncons/MFEM prefix, then `ctest -L mesh -LE gpu`. Timeout 45 minutes | `ubuntu-24.04` (do not change to `ubuntu-latest`) | No |
| `Tier B and nightly / Hosted minutes` is a different workflow | See usage alert | `ubuntu-latest` | No |
| Tier B MPI, GPU, perf | Nightly, manual dispatch, or a pull request labeled `run-heavy`, and only when `TIER_B_ENABLED` is `true` | Self-hosted labels below | Only after runners exist |

Pushes to `main` that change code run `Build and test`, `PETSc FVM gate`, and `Build clang -Werror`, so the squash-merged tree is built and later pull requests can reuse dependency and ccache entries on the default branch. Docs-only pushes (`docs/**`, `*.md`, `LICENSE`, `CODEOWNERS`) are ignored by `paths-ignore` and do not start the workflow. `cancel-in-progress` is on for main as well, so a burst of merges keeps only the latest build.

Draft pull requests run lint and `ci-ok`. The default, PETSc and clang jobs stay skipped until the pull request is marked ready (`ready_for_review`), which then runs the full check for same-repository code changes. Fork pull requests skip these jobs. `ci-ok` requires successful lint and accepts only `(success, success)` or `(skipped, skipped)` for `(build-test, petsc-fvm-gate)`. Every other pair fails. A failed or cancelled clang, mesh or desktop job also fails the gate.

Concurrency group `ci-<workflow>-<ref>` uses `cancel-in-progress`. A newer push cancels the older run on the same ref.

### Docs-only pulls

`CI / Lint` still runs on docs-only pull requests. `CI / Build and test`, `CI / PETSc FVM gate` and `CI / Build clang -Werror` are skipped when every changed file is `docs/**`, a `*.md` file, `LICENSE`, or `CODEOWNERS`. A docs-only push to `main` does not start the workflow. For the paired default/PETSc skip, `ci-ok` does not download artifacts or compare JUnit. That is why individual jobs are not required checks: GitHub treats a skipped required check as not passed.

### PR build configurations

The pull-request build-and-test configuration is GCC, `Release`, with no OS matrix. A separate clang `Release` build enables `CHIPCAE_WARNINGS_AS_ERRORS=ON` and compiles all default targets, including enabled test targets, without running CTest. It has a 20-minute timeout and feeds `ci-ok`. The nightly clang `Release` build remains separate and does not block pull requests.

The PR clang job pins major version 19 by installing `clang-19` and selecting `clang++-19` and `clang-19` explicitly in CMake. Ubuntu 24.04 provides [the `clang-19` package](https://packages.ubuntu.com/en/noble-updates/clang-19) in its updated Universe repositories. Both C and C++ compiler launchers are explicitly set to `ccache`. Its compiled targets do not import NumPy, SciPy, or h5py; those Python test dependencies remain in GCC `Build and test`.

The PR clang job does not install or enable Kokkos: the GCC Kokkos cache uses OpenMP/libgomp and is unsuitable for reuse with clang. Code requiring Kokkos, including the enabled material targets, remains covered by GCC `Build and test`; clang coverage with Kokkos requires a follow-up change.

### PR PETSc FVM coverage

The PETSc job builds all default targets in Release with MPI, PETSc, MFEM, ECAD,
HDF5 and jsoncons enabled. Kokkos remains optional and CUDA is off. It uses the
existing test registration, numerical assertions and TIMEOUT properties. CTest
runs serially with `--no-tests=error` and the anchored seven-name expression
shown in the Mac FVM section below. `junit-fvm-acceptance.xml` must contain
exactly those seven names, exactly seven records, no Disabled records and no
`skipped`, `failure` or `error` elements anywhere. Missing or malformed reports
fail. A failed CTest command keeps its nonzero status even when the report exists.

The independent comparison solver comes from the PR base (or previous push
commit). Its archived source receives the ruled `return std::move(out);`
to `return out;` warning fix in `vem_prism_hybrid.cpp` and the FEM target's direct
`LAPACK::LAPACK` dependency, if still needed. The latter supports MFEM prefixes
that do not export LAPACK. The archive also receives LAPACK's approved allowlist
entry. Both repairs preserve the main solver implementation;
the reference build keeps warnings as errors and rejects unexpected repair layouts.

`.github/scripts/build_pr_petsc_deps.sh [--verify-only] <prefix>` reuses the CPU
builder and pins in `tests/integration/mesh_p1/ci/deps.lock`: PETSc 3.26.1,
MFEM 4.10, METIS, HYPRE, HDF5 and jsoncons. CI uses the separate worktree prefix
`build-pr-petsc/prefix`; the CPU builder requires a worktree-local prefix.
Installed PETSc uses `PETSC_DIR=<prefix>` and an empty `PETSC_ARCH` in both the
environment and CMake arguments. Only MFEM's `FindPETSc.cmake`,
`FindPackageMultipass.cmake`, `ResolveCompilerPaths.cmake` and
`CorrectWindowsPaths.cmake` are exposed through
`<prefix>/share/pr-petsc/cmake`, so its FindHDF5 cannot shadow CMake's module.
Every cold or restored prefix runs the existing manifest/capability checks and
a fresh Release configure/link smoke check that discovers HDF5 and PETSc before
MFEM, matching the root project. Missing headers, libraries, finders or MFEM
PETSc support fail verification.

The shared CPU lock's `SYSTEM_MPI_VERSION=5.0.10-1` records the PR gate's
`ubuntu-latest` image, observed as Ubuntu 26.04. The `mesh-full` nightly runner
remains pinned to `ubuntu-24.04`, as listed above, and reads the same lock.
Its exact MPI package-version check will fail if that image's package differs
from the shared pin. Aligning the nightly runner and lock requires a separate
authorized change; this PR retains both version checks.

The prefix cache key includes ImageOS, the GCC version/target, the wrapper,
CPU builder, verifier, manifest writer, smoke sources and CPU lock hashes.
There is no fallback to a different prefix key. Compiler outputs use a separate
PETSc ccache namespace. Dependency, configure/build and test wall seconds and
cache-hit status go to `timings.txt`; the JUnit assertion prints individual
test seconds. Builds use two jobs. A cold build exceeding 90 minutes must be
reported with measured timings for an architect decision.

Default CTest selection and configuration are unchanged. After its two CTest
steps, `extract` writes `build/skips-default.json` and uploads it with
`tier-a-results-<run_id>-<run_attempt>`. The PETSc assertion is followed by `extract --set
passed`, which writes `coverage-names.txt` into
`petsc-fvm-results-<run_id>-<run_attempt>`. Both extraction modes immediately read their own
output back. Diagnostics and available reports are uploaded even on failure.

When the default and all seven gates succeed, `ci-ok` downloads all eight named artifacts from the
current run into separate directories. JUnit is authoritative; console text such
as “100% tests passed” is insufficient. Missing artifacts or reports fail the
comparison. The CLI keys each testcase strictly by `name`, ignoring `classname`,
and retains job, source file and message. Within each job's whole JUnit collection:

- S contains records with a `skipped` child.
- U contains `status="disabled"` records without `skipped` (case sensitive).
- R contains real passes without skipped/failure/error or Disabled status.
- Failed names and names in S∩R or U∩R are excluded from effective R. Failures
  and these inconsistencies fail comparison. Repeated records with the same
  state merge by name; default skip plus gate pass is coverage.

Let F be the seven fixed FVM names, D = default S∪U, P the union of
**effective R from mandatory jobs**, and A the explicitly assigned required
names. The persistent coverage requirement is `C = F ∪ A ∪ (P ∩ D)`.
Every assigned name must pass in its assigned job; a pass elsewhere cannot
rescue that job's skipped, Disabled, failed or absent required case. Jobs are
parsed separately, so skip/pass records in different jobs are valid coverage.
The dedicated PETSc acceptance report retains its exact-seven check.

`compare --mode conditional-c` (also the default) requires C⊆P. It prints all
D−P as uncovered and every historical baseline name absent from P as
`pending_baseline`, without failing solely for pending names outside C.
`--mode full-b` additionally requires D⊆P. Production explicitly uses
conditional-c; full-B activation requires the evidence and decisions below.
`coverage-names.txt` is the exported effective R, separate from the immutable
assignment copy `required-names.txt`. Each coverage copy must equal that job's own XML R;
production checks required names against the current registry.
The supplied default skip JSON must equal default S∪U.

Additional gates use repeatable
`--required-job ID JUNIT_DIR COVERAGE_FILE REQUIRED_NAMES_FILE`. The original
single-PETSc arguments and `extract` interface remain supported. Production
passes `--registry .github/scripts/ci_skip_jobs.json` to require every wired
job and its exact assignment. The registry tracks exactly 60 historical names,
with baseline dispositions 25/30/5, owners, intended jobs and wiring state; it
never authorizes an exemption. Historical dispositions stay unchanged when a
current execution assignment changes.

Artifact names include both run ID and attempt. Each artifact carries JUnit,
coverage and required-name copies, timings/cache evidence, and one
`metadata.json` with `job_id`, `sha`, `run_id`, `run_attempt`. The comparator
checks identity against GITHUB_SHA/GITHUB_RUN_ID/GITHUB_RUN_ATTEMPT, rejects
missing/duplicate jobs, missing files, malformed XML and empty collections,
and reports per-job sources, states, times and failures. Exit codes remain 0
(pass), 1 (test/coverage failure), 2 (invalid input). The result guard accepts
uniform success or uniform skipped across the default and all seven gates;
mixed results, failure and cancellation fail. Comparison diagnostics upload
on failure while the comparison shell preserves its original exit status.

Local commands use the same public CLI as CI (directories collect all
`junit*.xml` recursively; extract also accepts explicit files):

```sh
python3 .github/scripts/ci_skip_compare.py extract --junit build --out build/skips-default.json
python3 .github/scripts/ci_skip_compare.py extract --verify-only --junit build --out build/skips-default.json
python3 .github/scripts/ci_skip_compare.py extract --set passed --junit build-pr-petsc/app --out build-pr-petsc/app/coverage-names.txt
python3 .github/scripts/ci_skip_compare.py compare \
  --default-junit ci-compare/default --gate-junit ci-compare/gate \
  --coverage-names ci-compare/gate/app/coverage-names.txt \
  --skips-default ci-compare/default/skips-default.json \
  --mode conditional-c \
  --json-out compare-result.json --summary-out compare-summary.md
python3 -m unittest discover -s .github/scripts/testdata/ci_skip_compare -p 'test_*.py' -v
```

`extract --verify-only` never repairs or rewrites an existing copy. To diagnose
a red job, inspect uploaded dependency/configure/CTest logs, timings, CMakeCache
and JUnit; check the prefix with the wrapper's `--verify-only` mode. Invalid
cached capabilities fail rather than falling back silently. ECAD static-miniz,
dependency link failures and real FVM numerical failures must be escalated to
the responsible module; do not change product code, tolerances or skip rules
to make this infrastructure gate green. A fixture pass is not evidence of seven
numerical runs: PR acceptance must record gate and `ci-ok` success URLs from the
same run, actual cache state, phase times and all seven test times. PR metadata
must name different author/reviewer models; notification to Zhiwei remains the
designated owner's responsibility.

### Skip-cleanup rollout and remaining prerequisites

The 2026-12-05 16:17 OCCT ruling, acknowledged by the chief at 16:20 after
Zhiwei's direct approval, moves `import_assembly_accept`,
`import_assembly_accept_default`, `import_assembly_exit6` and
`import_assembly_split_report` into `occt-step-gate`. Their fixture generator
requires OCCT. `assembly_no_occt` stays in the OCCT-OFF PETSc job. This updates
the current assignment, preserving every product assertion and the historical
25/30/5 inventory. The prior assignment blocker is resolved by this ruling.

| Mandatory gate | Exact baseline assignment | Configuration |
| --- | --- | --- |
| petsc-fvm-gate | 21 baseline names plus six other original FVM names (27 unique) | Original seven invocation plus separate 20-name cleanup XML; PETSc/MPI/MFEM/ECAD/HDF5/JSONCONS/Open MPI; OCCT OFF; 90 minutes |
| occt-step-gate | Four synthetic STEP E2Es, fixture_recording, reportfields_step_box_a1, and four reassigned import cases (10) | Locked shared OCCT, cadquery-ocp, assembly geometry ON, ECAD and numerical dependencies; 180 minutes |
| jobmgr-protobuf-gate | Rows 33–47 (15 jobmgr names) | Protobuf compiler/library, locked discoverable jsoncons, Qt6 Core, offscreen; 60 minutes |
| vtk-cut-results-gate | cut_results_serial | vtk==9.7.2, h5py/numpy, existing s2_cut_minimal target; 60 minutes |
| vvccx-ccx-gate | vvccx_regen_l1 | CalculiX 2.23, exact reference package build, numpy/scipy; 60 minutes |
| realcase-synthetic-gate | Three realcase_real_case_* names | Synthetic repository fixtures, PETSc-class dependencies, shared OCCT fixture generator and geometry ON; 180 minutes |
| ecad-odbpp-negative-gate | import_assembly_odbpp_unavailable | ECAD/JSONCONS ON; ODB++ assembly capability OFF, checked after configure; 60 minutes |

All seven use literal ubuntu-latest, needs: lint and the build-test trigger.
All selected CTests use anchored exact names, --no-tests=error and explicit
JUnit outputs. Builds use at most two workers. Selection JSON and final JUnit
must equal the assigned sets; skipped, Disabled, failure and error are fatal.
The negative gate stops if target-advertised capabilities override cached OFF;
changing CMake to hide that conflict is outside this card. Geometry ON is
verified by executing geometry-dependent cases, not merely reading a flag.

CI-only dependency glue reuses build_pr_petsc_deps.sh for numerical jobs and
reads the existing CPU lock for jsoncons and OCCT. Shared OCCT's source release
is derived from SYSTEM_OCCT_VERSION, avoiding the lock's distro-specific binary
packages on a newer ubuntu-latest. The CalculiX package is the exact build
already recorded in tools/vv/calculix_demo_gate/README.md:
`calculix=2.23=pl5321h92dc11e_8`, available from the
[conda-forge file index](https://anaconda.org/conda-forge/calculix/files).
These source/package identities were checked during implementation; remote
availability alone is not execution or compatibility evidence. Caches hash the
lock, dependency/build scripts, runner image, compiler/platform and job config.
Each job records phase seconds, cache hit/size and total wall seconds. Keep the
PETSc limit at 90 minutes; exceeding it requires the chief's approved split or
timeout change below 360 minutes.

Wiring declares 52 historical names (58 including the six FVM additions).
This declaration does not establish same-SHA execution coverage. The eight
remaining historical names stay pending: material_T24,
unit_assembly_placeholder, integration_step_parts_e2e_placeholder, material_T25,
material_cu_mix_cuda, material_tableview_single_point_cuda,
e2e_derived_chamfer_lid and e2e_real_bulk_parts. The first three require owner
rewrites; material_T25 additionally needs real implementation before GPU wiring.

GPU options remain a free existing CUDA-capable self-hosted Linux machine,
a paid hosted GPU runner, or an explicitly approved rule change. Private STEP
options remain an approved available self-hosted machine with local inputs,
an owner rewrite to synthetic fixtures, or an explicitly approved rule change.
No runner is provisioned here. Any paid proposal must first recheck current
[GitHub runner pricing](https://docs.github.com/en/billing/reference/actions-runner-pricing),
account eligibility and the USD 100/month ceiling; historical prices are not a
current quote. Neither pending decisions nor local-only inputs count as passes.

Full B stays blocked until 55 category-①/② names have same-SHA mandatory-job
execution evidence, all five category-③ written decisions have been executed,
and Disabled handling has written confirmation. Main's #417 restoration now
registers pending_missing and pending_missing_reverse as enabled; the other
three historical Disabled cases remain disabled, with five additional backend
cases still disabled. Do not infer a disposition from that restoration.

Local implementation checks on 2026-12-05 executed the following cases with
zero skipped/Disabled/failure/error elements in their JUnit reports. These are
local measurements, not hosted cold-build or same-run coverage evidence:

| Local configuration/selection | Passed | Measured CTest wall seconds |
| --- | ---: | ---: |
| ECAD/JSONCONS ON, OCCT/ODB++ capability OFF: assembly_no_occt and import_assembly_odbpp_unavailable | 2 | 0.10 |
| Shared OCCT 7.6.3, geometry ON: four reassigned import cases | 4 | 1.37 |
| Protobuf compiler/library and Qt6 Core: exact jobmgr group | 15 | 5.26 |
| vtk==9.7.2: cut_results_serial | 1 | 0.99 |
| CalculiX 2.23 reference package: vvccx_regen_l1 | 1 | 46.79 |
| PETSc/MPI/MFEM/ECAD/HDF5/JSONCONS, OCCT OFF: exact 20-name cleanup selection | 20 | 629.13 |

The local expanded PETSc Release build (warnings-as-errors, two workers) also
passed. Fresh Ninja logs measure an 803.837-second application command span and
a 76.496-second independent-main command span. These used existing local
PETSc/MFEM/HDF5 prefixes and cached source archives; they exclude dependency
acquisition and build-slot waiting and do not establish hosted total wall time.

No push or PR is part of this implementation pass. Hosted job URLs, green
ci-ok, expanded PETSc wall time and OCCT cold-build measurements must be added
to each incremental PR when run; local fixture results cannot replace them.
The chief's post-PR notification, PR deadline and deferred owner-card dates
remain open. Product failures belong to the owning module: stop, report, and
resume after its fix merges; never change assertions, tolerances or skip rules.

### Moving the build off GitHub-hosted runners

Set the repository variable `TIER_A_RUNNER` to one runner label. Leave it unset to keep `ubuntu-latest`. The variable is a single label string, not a JSON array. `CI / Lint` stays on `ubuntu-latest` so the lint input to `ci-ok` does not depend on a self-hosted pool.

Do not point `TIER_A_RUNNER` at a label that has no runner. The execution timeouts are 30 minutes for `Build and test` and 20 minutes for `Build clang -Werror`.

### Compiler cache

Hosted Linux `Build and test` (including Kokkos), `Build clang -Werror`, and mesh builds use at most four jobs, selected from `nproc` with a fallback of two if it fails or returns an invalid count. The explicit `cmake --build --parallel` limit avoids unbounded Make parallelism exhausting runner memory.

The Linux build jobs install `ccache` and use `${{ github.workspace }}/.ccache` as `CCACHE_DIR`, restored with `actions/cache`. This applies to `ci.yml`, `mesh.yml`, `nightly-mesh-fulldep.yml`, `nightly-mpi.yml`, and `nightly-mpi-gpu.yml`. The GCC Release key starts with `ccache-gcc-release-`; the PR clang Release key and restore prefix use `ccache-clang-release-19-`, with the same cache directory and `CCACHE_MAXSIZE=200M` as GCC. Keep the clang major version in both the key and restore prefix aligned with the installed compiler; there is no fallback to other major versions. Both PR builds print ccache statistics; clang also prints its version and the configured `CMAKE_CXX_COMPILER` cache path, then fails Configure unless the compiler name is `clang++-19`. The cache path is compiler-path evidence, not `CMAKE_CXX_COMPILER_ID`. Full-dependency mesh uses `ccache-k1-fulldep-` and `CCACHE_MAXSIZE=500M`. Keep each job's existing compiler/configuration keys isolated. Explicit `-DCMAKE_C_COMPILER_LAUNCHER=ccache` and `-DCMAKE_CXX_COMPILER_LAUNCHER=ccache` settings take precedence over automatic detection.

For local builds, install `ccache` on PATH and keep `/workspace/tasks/shim` first on PATH. The shim and `/workspace/tasks/slot.sh` default `CCACHE_DIR` to `/workspace/.ccache` and export missing C/C++ launcher environment variables as `ccache`. Supplied environment values are preserved. Slot limits remain three slots, `-j3`, nice 10, with nested commands using `CHIPCAE_SLOT_HELD`. Configure a new build directory to initialize CMake launchers from the environment. The CMake module independently finds ccache and fills empty C/C++ launchers; without ccache, configuration and tool execution proceed normally.

```sh
export PATH=/workspace/tasks/shim:$PATH
cmake -S . -B build-local-cache -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-local-cache
CCACHE_DIR=/workspace/.ccache ccache --show-stats
```

The Mac self-hosted runner convention from the pending PR #64 draft is `CCACHE_DIR=$HOME/chipcae-ci/ccache` with `CCACHE_MAXSIZE=2G`. This documents the convention; the draft workflow is unchanged.

### Nightly mesh full-dependency cache

File: `.github/workflows/nightly-mesh-fulldep.yml`. The job caches only `build-k1-deps/prefix` (METIS, hypre, HDF5, jsoncons, MFEM; about 95 MiB uncompressed). It does not cache `src` or `*-build`. OpenMPI stays an apt package, pinned in `tests/integration/mesh_p1/ci/deps.lock` as `libopenmpi-dev` 5.0.10-1 on ubuntu-26.04 (current ubuntu-latest). The prefix key is `k1-deps-` plus the runner `ImageOS`, the compiler identity (`g++ -dumpmachine`-gcc-`-dumpfullversion`), and `hashFiles` of `deps.lock` and `build_deps_cpu.sh`. It does not include repository sources, and it has no `restore-keys`. A separate `ccache` entry uses the key prefix `ccache-k1-fulldep-` and `CCACHE_MAXSIZE=500M`. Do not share `ccache-gcc-release-`, `ccache-gcc-mpi-`, `ccache-clang-release-`, or `ccache-cuda-kokkos-` with this job.

On an exact prefix hit the job verifies `.k1-manifest` (compiler, ImageOS, MPI pin, dependency versions, and sha256 of the listed libraries and CMake configs) and runs a small `find_package(HYPRE/HDF5/MFEM)` link self-test. A failed check discards the prefix, deletes that cache key, and rebuilds. `workflow_dispatch` has `rebuild_deps` to force that path. The prefix is saved only after a complete build on a run whose tests passed. The job still restores the prefix when tests are skipped, so GitHub's 7-day unused eviction does not drop a warm cache after a quiet week.

A measured cold run on main (43944561893, commit `09b62f9`) took 32 minutes 9 seconds, of which the dependency build was about 29.6 minutes (MFEM about 23 minutes) and `ctest` 13.67 seconds. The warm-cache target is ≤ 10 minutes (plan estimate 2–5 minutes). The 45-minute timeout is unchanged. If a warm run exceeds 10 minutes, or the monthly total looks set to cross the 1,200-minute warning line, the job can be narrowed to Beijing Tuesday and Friday (still using cron `0 18 * * 0-4`) by setting the repository variable `MESH_FULLDEP_NARROW` to `true` by hand. A change to `deps.lock` or `build_deps_cpu.sh` still runs that weekday. The variable is read with a default of off; this change does not create it.

An older combined prefix+ccache entry named `k1-linux-metis5.1.0-hypre3.2.1-hdf51.14.6-jsoncons1.4.0-mfem4.10-x86_64-linux-gnu-gcc-13.3.0-93add7c7…` (about 60.77 MiB compressed, written by run 43944561893) is left in place until the new key has been measured warm. Do not restore it into the split caches.

### Artifacts

The build job uploads `build/junit.xml` and `build/junit-rest.xml` from the two CTest tier selections, plus the perf summary and compare JSON. Retention is 7 days. The nightly clang job uploads its own JUnit file.

### CTest tier and owner labels

Every test has exactly one tier (`unit`, `module`, `highmem`, `perf`, `acceptance`)
and one `owner:<MODULE>` label (`M1`–`M7`, `INT`, `ARCH`, `INFRA`). Existing topic
labels remain available. `cmake/ChipcaeTestTiers.cmake` assigns and validates labels
centrally; its longest source-prefix table defines ownership. Auto-collected tests
record their source file; manual tests use their registration directory and the
documented name overrides. Add a specific prefix there when a new area needs one.

For a new test, choose `unit` for checks taking seconds, `module` for numerical,
MPI, MMS/convergence or module integration checks (including TIMEOUT ≥ 120 s),
`perf` for timing/throughput, and `acceptance` for install, nightly, real-case and
end-to-end checks. An explicit tier wins; conflicting tiers fail configuration.
Without an explicit tier, perf takes precedence over acceptance, then module,
then unit. Auto-collected tests default to TIMEOUT 120 s and therefore module.
`highmem` is reserved for the three measured tests sharing `chipcae_highmem`;
never add it based only on timeout or test size. Run `ctest -R '^ctest_tier_labels$'`
to audit the full configured inventory.

Hosted PR CI runs `-L '^(unit|module)$'` first, then `-LE '^(unit|module)$'`, so
all previously configured merge-gating tests still run. Hosted lacks MFEM/PETSc,
so it configures no highmem tests. The Mac runs highmem at 02:00 Beijing and
acceptance plus serial perf at 03:00. To offload highmem for a branch, run
`gh workflow run mac-highmem.yml --ref <branch>`.

### E8 validation (2026-11-17)

Local Release build (`cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release` and `cmake --build build-release --parallel 4`) succeeded. All 12 tests passed with `ctest --test-dir build-release --output-on-failure`; clang-format 23.1.5 passed its dry-run check. The local environment had no Kokkos installation, so CMake skipped the optional material library.

Hosted run [43995538668](https://github.com/dzw05/chipcae/actions/runs/43995538668) passed Lint and Build and test but failed Mesh because the target list omitted `chipcae_test_copper_map`, even though `copper_map_analytic` is registered with CTest's `mesh` label. `.github/workflows/mesh.yml` now builds that target. The matching local mesh workflow configuration builds all five selected tests and passes them. Use `gh run view 43995538668` to inspect the hosted run; invoking `gh run view` non-interactively without a run ID produces the CLI usage error shown in the original report.

### E7 validation (2026-11-17)

Local Release build (`cmake -S . -B build-e7-release -G Ninja -DCMAKE_BUILD_TYPE=Release` and `cmake --build build-e7-release --parallel 4`) succeeded. All 17 tests passed with `ctest --test-dir build-e7-release --output-on-failure`; clang-format 23.1.5 passed its dry-run check. The hosted run [44005172573](https://github.com/dzw05/chipcae/actions/runs/44005172573) passed Lint, Build and test, Mesh tests, and `ci-ok`. The reported `run or job ID required when not running interactively` text is `gh` usage output from running `gh run view` without an ID; it is not a CI failure. To inspect a run non-interactively, include its ID, for example `gh run view 44005172573`.

### E9 validation (2026-11-17)

Hosted run [44007926671](https://github.com/dzw05/chipcae/actions/runs/44007926671) passed Lint but failed Build and test. The compile error was `-Werror=unused-but-set-variable` for `accept_b` in `kernel/src/import_main.cpp`: the argument is parsed for both builds but only read when ECAD is enabled. Marking it `[[maybe_unused]]` fixes the ECAD-disabled CI build. The `run or job ID required when not running interactively` text came from invoking `gh run view` without the run ID; it was a separate CLI usage error.

Local Release validation with the hosted CI configuration (`CHIPCAE_WARNINGS_AS_ERRORS=ON`, ECAD and Kokkos disabled) built successfully and passed all 15 registered CTest tests. The E9 ECAD-enabled Release build also succeeded and all 21 tests passed. clang-format 23.1.5 passed its dry-run check.

## Merge gate

`main` does not use branch protection. The only hard gate is the aggregate job `CI / ci-ok` in the `CI` workflow (ADR-0006). Do not enable branch protection or a ruleset, and do not mark `CI / Lint` or `CI / Build and test` as required checks.

`ci-ok` runs with `if: always()` after all five inputs: `lint`, `build-test`, `build-clang-werror`, `mesh`, and `desktop`. It passes only when lint is `success` and each of the other four inputs is `success` or `skipped`. It fails when lint is skipped or any input fails or is cancelled, including a per-commit iteration or memory-gate failure in `build-test`. Drafts and docs-only pulls skip both build jobs, so `ci-ok` still passes if lint passed and the remaining inputs succeed or are skipped. A code push to `main` runs both build jobs.

Mesh and Desktop already feed `ci-ok`, counting `skipped` as passing. Do not give individual input jobs their own required checks.

## Tier B

File: `.github/workflows/nightly-mpi-gpu.yml`.

Schedule: `0 18 * * *` (18:00 UTC every day). That is **02:00 Asia/Shanghai** on the following calendar day. China standard time is UTC+8 and does not observe daylight saving.

Triggers besides the schedule:

- `workflow_dispatch`
- `pull_request` type `labeled`, and the label is `run-heavy`

Other labels start the workflow and then skip every job, which does not consume a runner.

### Gate

Tier B jobs do not start unless the repository variable `TIER_B_ENABLED` is the string `true`. A skipped job is not billed and does not request a self-hosted runner.

No cloud vendor is selected. The workflows contain no cloud credentials, no provider CLI, and no cloud login action.

When `run-heavy` is applied and `TIER_B_ENABLED` is not `true`, one short hosted job (`Tier B disabled`) prints that fact and exits. It does not provision anything.

### Runner labels

Override a label list with a repository variable set to a JSON array. Unset means the default in the workflow.

| Job | Default `runs-on` | Variable |
| --- | --- | --- |
| MPI (more than 2 ranks) | `[self-hosted, linux, x64, mpi]` | `TIER_B_MPI_RUNS_ON` |
| GPU | `[self-hosted, linux, gpu]` | `TIER_B_GPU_RUNS_ON` |
| Perf baseline | `[self-hosted, linux, x64]` | `TIER_B_PERF_RUNS_ON` |

The hosted weekday job `Nightly MPI communication` (`.github/workflows/nightly-mpi.yml`) builds with `-DCHIPCAE_ENABLE_MPI=ON` and runs `par_mpi_2` / `par_mpi_4`, which call `Communicator::allreduce_sum` and `deterministic_allreduce_sum` under `mpirun`. That is the real MPI communication path. The Tier B MPI job remains a self-hosted skeleton for ranks above the hosted quota and still does not block a merge.

The GPU job does not launch a device binary. Daily CUDA on the hosted nightly remains compile-only (`nvcc -c bench/cuda/smoke.cu`). The weekday `Nightly CUDA Kokkos core compile` job additionally builds Kokkos with CUDA and compiles `chipcae_core` plus the core/par tests so the A3 pinned-staging `static_assert` is checked. Those binaries are not executed. This CUDA Kokkos path has not been compiled on the development machine (no nvcc); the first scheduled run is the verification.

### Enabling Tier B later

1. Attach ephemeral runners that carry the labels above. The vendor choice stays outside this repo.
2. Set `TIER_B_ENABLED` to `true`.
3. Optionally replace the JSON label arrays.
4. Add the `run-heavy` label to a pull request, or wait for 18:00 UTC.

## Performance gate

Defaults live in `bench/perf_config.yaml`. The unit tests lock those numbers. The harness and the compare script are `tools/perf/harness.py` and `tools/perf/compare_baseline.py`. They do not link into the solvers.

The hosted pull-request job runs one microbenchmark: a standalone 3D Poisson conjugate-gradient solve (`bench/poisson_microbench`, grid 48, 110,592 unknowns) built by `bench/Makefile`, not by the chipcae CMake build. It solves to a linear relative residual of at most `1e-12`. Newton iteration count is 1 because the problem is linear. End-to-end CPU, end-to-end GPU, and scaling kinds are configured and covered by tests; the binary reports end-to-end kinds as not implemented. Scaling, when a Tier B job runs it, keeps the faster of two runs.

### Repetitions

| Kind | Warm-up (discarded) | N | Aggregate |
| --- | --- | --- | --- |
| Microbenchmark | 1 | 7 | Median |
| End-to-end CPU | 0 | 3 | Median |
| End-to-end GPU | 1 | 3 | Median |
| Scaling | 0 | 2 | The faster run (lower wall time), and the other fields from that same run |

Each run's JSON has wall time split into mesh, assembly, solve, and IO, plus DOF/s, linear and Newton iteration counts, and peak memory (host RSS and GPU bytes). The summary reports the median and the median absolute deviation (MAD) of the repeats.

### Noise

If the coefficient of variation of wall time is above 5%, the harness repeats the set once. If it is still above 5%, that timing metric is **inconclusive**. An inconclusive metric does not block. The compare step writes `inconclusive=true` to the job output. Hosted pull requests do not open an issue for that flag (it would fire on ordinary runner noise). The Tier B perf job's output is the hook for a later step that opens an issue. Iteration counts and peak memory are judged on their own scatter; a noisy timer does not erase an iteration or memory regression.

### Baseline

The reference is the median of the last K successful samples with the same runner label and build config.

- Nightly: K = 10
- Per-commit: K = 20

Samples live in `bench/baselines/`. The file shipped here has an empty sample list, so the first compares report `no_baseline` and do not block.

Baselines are never rewritten by CI. `tools/perf/append_baseline.py` refuses to run when `CI` is set. A change to a baseline file that already exists on the base branch fails `CI / Lint` unless the pull request has the label `perf-baseline-update`. Adding a new baseline file does not need the label.

An improvement larger than 10% sets `improvement_hint` and does not fail the job.

### Thresholds

Per-commit, the only blocking metrics are:

| Metric | Warn | Block |
| --- | --- | --- |
| Newton and linear iteration counts | above 2% | above 10% |
| Peak memory (host RSS and GPU bytes) | above 5% | above 10% |

Wall time and DOF/s are informational on every per-commit compare, including Tier B. The compare report still records whether wall time is above 10% **and** outside the baseline median plus 3×MAD (`legacy_would_block`). That flag does not fail the job.

Hosted Tier A timing never blocks and never sets the next-day hold.

Nightly, on Tier B (`--tier b --profile nightly`):

| Metric | Warn | Effect above the ceiling |
| --- | --- | --- |
| Wall time or DOF/s | above 5% | Above 15%, status `block_next_day`. The process still exits 0 |
| Iteration counts and peak memory | same as per-commit | Exit 1. This fails the Tier B perf job |

`block_next_day` is a hold signal for the **next day's merges**, not a red X on the nightly job. It is written to the job output and to `build/perf-compare.json`. Hosted runs never set it. It is not an automatic merge gate. Treat a Tier B nightly run whose output `block_next_day` is `true` as a hold: do not merge the following day until the regression is explained or accepted with `perf-baseline-update`.

## CPU / GPU consistency

`tools/consistency/compare.py` compares two JSON records. Bitwise equality is not required.

A case is eligible only when both sides report:

- linear relative residual ≤ `1e-12` (a direct solver may report 0)
- Newton tolerance ≤ `1e-10`

On an eligible pair the compare blocks when any of these fail:

- warpage relative difference > `1e-6`
- displacement relative L2 difference > `1e-6`
- max absolute integration-point stress difference > `1e-6` × max `|stress|`

This is a correctness gate. Any failure exits 1. The pull-request lint job runs the synthetic unit tests. There is no GPU execution on a hosted runner.

## Usage alert

`.github/workflows/actions-usage.yml` runs at **01:00 UTC** (09:00 Asia/Shanghai) and on manual dispatch.

`GITHUB_TOKEN` cannot read Actions billing. The job calls the billing API only when the secret `ACTIONS_BILLING_TOKEN` is set. This change does not create that secret. Without it, the job prints a skip line and exits 0.

The token has to be able to read the owner billing endpoint:

- `GET /orgs/{owner}/settings/billing/actions`, or
- `GET /users/{owner}/settings/billing/actions`

A classic personal access token needs the `user` or `admin:org` scope that can read that endpoint. A fine-grained token needs read access to Actions billing for the owner. Store it as the Actions secret `ACTIONS_BILLING_TOKEN`. Do not put it in the workflow file.

The API returns the **account** total for the billing period, not this repository alone. The alert treats that total as the number that must stay inside the 1,500-minute chipcae budget.

At 80% of the budget (1,200 minutes, unless `ACTIONS_MINUTE_BUDGET` or `ACTIONS_USAGE_ALERT_FRACTION` is set) the job opens or updates an issue titled `[actions-usage] Hosted Actions minutes are past 80% of the chipcae budget`.

## Who can start a run

Pushes by the Cursor agent identity (`cursoragent` / `cursor[bot]`) are not a reliable way to start Actions on this repository. A push by `dzw05` is what reliably starts the workflows. The cold and nightly runs below exist because `dzw05` pushed empty commit `c30a289`; GitHub then ran the workflows for `cbb8b5b`. Commit `c3d65bc` (the ccache path fix, pushed by `cursoragent`) has no Actions run. A later `cursor[bot]` pull-request run did complete on `fbb160e` (run 43900495478). Do not read a missing check on an agent push as a passing or failing build.

## Monthly estimate

Billed minutes are the job duration rounded up to the next minute. A skipped job costs 0. Drafts still run lint (about 11 seconds) and skip the build. Docs-only pulls do not start the build. Pushes to `main` do not build.

### Measured job time

Both workflows succeeded. Times are UTC, from `gh run view --json jobs` on 2026-11-16.

E5 CI run [43994466980](https://github.com/dzw05/chipcae/actions/runs/43994466980) exposed a GCC `-Werror=missing-field-initializers` failure in `geometry/src/import_thresholds.cpp`: the `Defect` aggregate initializer did not include the fields added by E5. The initializer now supplies all fields. Local Release validation with warnings as errors passed; hosted CI has not been rerun because this fix is being committed without a push.

- CI: run [43899064936](https://github.com/dzw05/chipcae/actions/runs/43899064936), head `cbb8b5b`.
- Measure hosted nightly: run [43899065127](https://github.com/dzw05/chipcae/actions/runs/43899065127), same head. That workflow has since been removed so later pull requests do not compile CUDA.

| Job | Run | Wall time | Billed minutes (ceil) | Cache |
| --- | --- | --- | --- | --- |
| `CI / Lint` | 43899064936 | 15:41:24→15:41:33, 9 s | 1 | pip cache miss |
| `CI / Build and test` | 43899064936 | 15:41:37→15:42:27, 50 s | 1 | cold. `actions/cache` reported no `~/.cache/ccache` entry and did not save one |
| `CI / Build and test` | [43900495478](https://github.com/dzw05/chipcae/actions/runs/43900495478) | 15:49:12→15:49:51, 39 s | 1 | warm. ccache 21/21 hits, 0 misses. Head `fbb160e` |
| Nightly clang | 43899065127 | 39 s | 1 | cold |
| Nightly CUDA compile | 43899065127 | 15:41:25→15:44:26, about 3 min 1 s | 4 | `nvcc -c` only, not executed |
| Actions usage | 43899065127 | 7 s | 1 | no billing token, skip path |

The cold build is already at the 1-minute billing floor (50 s rounds up to 1). The warm rebuild is faster on the clock (39 s, 100% ccache hits) and still bills 1 minute.

### Assumptions (updated 2026-11-17)

- 22 workdays in a 30-day month, 8 weekend days.
- **2 code pull requests per workday.** Each runs Lint and Build and test.
- **2–3 code pushes to `main` per workday** also run Build and test (concurrency cancels superseded runs). Docs-only pushes do not start the workflow.
- Every calendar day: nightly clang, nightly CUDA smoke (`nvcc -c bench/cuda/smoke.cu`), and the usage check, each skipped when main has had no commits in the last 24 hours.
- Beijing workdays only (cron `0 18 * * 0-4`): hosted MPI communication tests and CUDA Kokkos core compile, also skipped when main is unchanged in the last 24 hours. Remeasure billed minutes after the first green CUDA Kokkos run. Do not delete the daily smoke.cu job until that first green run.
- Beijing workdays only, same cron: nightly mesh full-dependency tests, skipped when `schema/`, `mesh/`, `core/`, and the mesh dependency pins are unchanged since the last success. Count at most 22 runs, typically fewer. A warm run is planned at 4–8 billed minutes; a cold start is about 32 minutes. The 650–830-minute table below did not include this job; the row and the revised total add it.
- Tier B stays off, so it adds 0 hosted minutes.
- PR Build and test is billed at 3 minutes (measured 2:26 on PR #19).

| Item | Times / month | Billed minutes each | Total |
| --- | --- | --- | --- |
| PR build-test | 44 | 3 | 132 |
| Lint (PR + push) | 66 | 1 | 66 |
| Daily clang | 30 (often skipped) | 2 | 60 |
| Daily CUDA smoke | 30 (often skipped; drop after first green Kokkos CUDA run, saving ~120) | 4 | 120 |
| Daily usage check | 30 | 1 | 30 |
| Weekday MPI | 22 | 3 | 66 |
| Weekday CUDA Kokkos (hot cache ~8 min; 1–2 cold starts at 30–40 min amortized) | 22 | ~10 | ~220 |
| Main build-test (gross 130–200; net ~60–130 after cache reuse and nightly dedup) | ~44–66 | 3 | net ~60–130 |
| Weekday mesh full-dependency (hot cache ~4–8 min; one 32-minute cold start amortized) | ≤22 (only when mesh/deps change) | ~4–8 hot, 32 cold | ~90–180 |
| **Total after this change** | | | **about 740–1010** |
| After dropping the daily smoke.cu job | | | **about 620–890** |

The previous 650–830-minute planning total did not include the mesh full-dependency job. With a warm prefix cache the revised 740–1010 minutes still stays under the 1,200-minute warning line and the 2,000-minute free allowance (the project budget is 1,500). If this job ran cold every weekday, 22 × 32 ≈ 704 minutes on top of 650–830 would cross the warning line; that is why the prefix is cached first and the Tuesday/Friday narrowing stays off until a warm run is measured. The other risk is a cold CUDA Kokkos build hitting the 40-minute timeout. Re-measure after the first green CUDA Kokkos run and the first warm mesh full-dependency run.

When a writer drops an event-log tail it writes `<path>.corrupt-<offset>`, or `<path>.corrupt-<offset>-<n>` if that name already exists. The library does not rotate or delete these files; the operator cleans them up.

## What is intentionally out of this tree

- The Poisson binary is built with `bench/Makefile`, not the chipcae CMake build. The branch also merges `main`, which has its own `cmake/` and `core/` changes.
- FCBGA and 2.5D benchmark specs are not added. A later change will land them.
- No Ansys project files, APDL, or comparison results.
- Open-source reference solvers are not dependencies and are not linked.
- No cloud account, runner image, or credential.

## Mac 高内存 runner

`Mac highmem`（`.github/workflows/mac-highmem.yml`）每天 UTC 18:00（次日北京时间
02:00）及手动 `workflow_dispatch` 运行，使用 `[self-hosted, macOS, ARM64]`。
本仓库是公开仓库；为隔离 fork 提交，工作流不接 PR 事件，job 再限制
`github.repository == 'dzw05/chipcae'`，只有 `contents: read` 权限。
这补充了上文较早的 Linux/private 描述：Mac 已有独立的自托管工作流。
该工作流独立验收 highmem 与 FVM，不改变托管 CI 的测试选择、required checks 或 `ci-ok`；
`CI / ci-ok` 的结果需要单独记录。

工具链与 MPI/PETSc/HDF5/METIS/HYPRE/OpenBLAS 来自现有
`$HOME/chipcae-env/env`，支持 conda-forge 的带前缀 Clang。额外依赖为
`$HOME/chipcae-mac/deps/mfem`（MFEM 4.8，共享库，MPI/PETSc/METIS/HYPRE）及
`$HOME/chipcae-mac/deps/jsoncons`（1.4.0）。conda 的 MFEM 若禁用了 PETSc 不能替代。
构建在 runner 工作区的 `build`，Release 开启 MPI/HDF5/MFEM/JSONCONS/ECAD，仍关闭
OCCT 和 assembly geometry；ECAD 所需 Clipper2/Expat/miniz 由现有 FetchContent 下载。
三个依赖前缀一起传给 CMake。暂用 `-L$HOME/chipcae-env/env/lib -llapack -lblas` 解决求解器链接；
`chipcae-solve` 的 `find_package(LAPACK)` 留给单独 M3 CMake 卡。

首席在 Mac 上从已有工具链环境先执行检查（CI 只检查，不安装）：

```bash
bash .github/scripts/mac_highmem_deps.sh --check
python3 -c "import numpy, h5py"
```

Python 检查位于工具链激活之后、测试之前，导入失败直接使 job 失败。缺依赖时先报告，
取得确认后才允许向 `~/chipcae-env` 或 `~/chipcae-mac` 安装；不得修改
`~/chipcae-ci` 或 `~/actions-runner`。以下安装命令仅供获确认后的所有者使用：

```bash
bash .github/scripts/mac_highmem_deps.sh --install
# --prefix 是依赖根，子目录固定为 mfem 和 jsoncons。
bash .github/scripts/mac_highmem_deps.sh --install --prefix "$HOME/chipcae-mac/custom-deps"
bash .github/scripts/mac_highmem_deps.sh --check --prefix "$HOME/chipcae-mac/custom-deps"
```

`--check` 逐项输出 OK/MISSING，汇总缺失依赖并失败；缺少编译器、MPI launcher、
HDF5、METIS 或 HYPRE 时须由 runner 所有者修复已有环境。`--install` 只从官方
GitHub 发布标签归档安装 MFEM 4.8 和 jsoncons 1.4.0，不安装其它依赖，不修改工具链。
构建选项依据 [MFEM 4.8 配置](https://github.com/mfem/mfem/blob/v4.8/config/defaults.cmake)
及 [jsoncons 1.4.0 CMake](https://github.com/danielaparker/jsoncons/blob/v1.4.0/CMakeLists.txt)。
脚本用 Python realpath 规范化路径，先检查根、两个安装目标及工作目录的符号链接和
目录边界；越界时在创建目录或下载前退出。源码、归档、临时文件与构建树保留在
`$HOME/chipcae-mac/.highmem-work/install.*`，可由所有者事后清理。
有效安装分别跳过，重复安装不重写文件，安装后重跑检查；构建最多六路，关闭依赖的
测试、示例和 miniapps。自定义前缀供手工使用，工作流仍使用默认前缀。

测试在同一构建中分为互斥的五次调用，依次经过两个 mandatory 门再跑信息段：
分区发现成功且未取消时，即使 highmem 测试或其 JUnit 断言失败，FVM mandatory 段仍执行；
两个 mandatory 门各自保留失败状态。

| 段 | 选择 | 并发 | 状态 |
| --- | --- | --- | --- |
| a | `-L highmem` | 1 | 必须通过 |
| FVM acceptance | 下列七名精确锚定正则，`--no-tests=error` | 1 | 必须通过 |
| b1 | `-L mpi -LE highmem` | 2 | informational |
| b2 | 命令任意位置出现实际 `mpiexec`/`mpirun` token，且无 mpi/highmem 标签，再排除七项 FVM | 2 | informational |
| c | `-LE 'highmem\|mpi'`，再排除 b2 与七项 FVM 的并集 | 6，timeout 900 s | informational |

FVM acceptance 在仓库根目录执行，沿用各测试已有 TIMEOUT，不加超时覆盖：

```bash
ctest --test-dir build -R '^(fvm_fvm_case_e2e|solve_fvm_thermal|solve_fvm_thermal_cut|solve_fvm_thermal_np2|solve_fvm_elastic|solve_fvm_bimetal|solve_fvm_elastic_np2)$' --no-tests=error -j 1 --output-on-failure --output-junit "$PWD/build/junit-fvm-acceptance.xml"
```

这七项逐字为 `fvm_fvm_case_e2e`、`solve_fvm_thermal`、`solve_fvm_thermal_cut`、
`solve_fvm_thermal_np2`、`solve_fvm_elastic`、`solve_fvm_bimetal`、`solve_fvm_elastic_np2`。
按 PR #290 首席裁定，本卡只验收这七项真跑、0 SKIP 和 JUnit 形状正确，不作精度达标声明。
`fvm_fvm_case_e2e` 沿用 PR #236 裁定：0.02 为暂行门，待 vertex-recon 恢复 0.01；
恢复工作归 `solve-fvm-vertex-recon` / `solve-fvm-tmax-vertex` 卡，本卡不改测试源码。
六个 solver 测试要求 MFEM 启用 PETSc，两个 `_np2` 还要求 MPI。E2E 要求 ECAD、
MFEM、MPI、HDF5 及应用目标可用，现有 CMake 才会注入应用和 launcher 环境变量。
Mac 构建后须检查 `ctest --test-dir build -N --show-only=json-v1` 的实际输出：七项全部
注册；E2E 的 `CHIPCAE_IMPORT_EXE`、`CHIPCAE_PREVIEW_EXE`、`CHIPCAE_SOLVE_EXE`、
`CHIPCAE_FVM_LOADER_PROBE` 分别指向可执行的三个应用和生成的 `fvm_case_loader_probe`；
`CHIPCAE_MPIEXEC` 指向可执行 launcher，`CHIPCAE_MPIEXEC_NUMPROC_FLAG`、
`CHIPCAE_MPIEXEC_PREFLAGS`、`CHIPCAE_MPIEXEC_POSTFLAGS` 已注入（前后 flags 可为空）。
还须用 JSON 中 E2E command 选定的 Python 解释器执行 `-c "import numpy, h5py"`，
核对与激活后的 `python3` 一致。

独立的 `Assert FVM acceptance JUnit` 以 `if: always()` 解析
`build/junit-fvm-acceptance.xml`，打印每个 testcase 名称和秒数，要求
`names == required` 且 `len(cases) == 7`，全 XML 的 `skipped`、`failure`、`error`
元素均为零。文件缺失、XML 损坏、空报告、缺项、多项、重复、大小写不符或 SKIP（77）
都失败；CTest 非零退出码原样传播，不以 JUnit 门覆盖。

构建后仅获取一次 CTest JSON，读取 LABELS 和包括 Python wrapper 参数在内的全部
命令 token，排序去重 b2 名单并转义正则元字符；`unlabeled_regex` 只包含 b2，另以
`c_exclusion_regex` 锚定排除 b2 与七项 FVM 的并集。b2 为空时日志写「无」，省略 b2
调用，但 c 仍排除七项 FVM。两个 `_np2` 从 b2 移入 mandatory，仍参与 rank 审计；
b1 与 highmem 的选取不变，七项当前均无 mpi 标签。其他 FVM 测试（含
`solve_fvm_elastic_concave` 与 `solve_fvm_elastic_benchmark`）保留原分区。
预期 b2 为 `solve_pipeline`、`solve_preview_mesh_digest`、`solve_fem_thermal_bow`、
`install_smoke`、`install_relocate`、`cpack_tgz`；其中 relocate 虽只 preview，仍携带
launcher。实际配置名单以 Mac 日志为准；不能发现不暴露 launcher token 的内部 MPI
调用，修改 wrapper/profile 后必须重新审计。

当前 rank 审计：直接注册最大 4；求解/预览 wrapper 最大 2；parts 和
`mesh_digest_mpi` 最大 3；install smoke/cpack 读取分布式 local profile 的 4 ranks，
relocate 当前不启动 MPI。因此 b1/b2 用 N=2，约最多 8 个 MPI ranks；若显式命令超过
4 ranks，自动改 N=1。构建/其余测试六路，`OMP_NUM_THREADS=1`、`OMP_PROC_BIND=false`。
`mesh_hash_preview_np` 内部查找 MPI 并运行至 3 ranks，未暴露 launcher token 且无 mpi
标签，所以仍在 c；这也使 N=2 不能作为整个 job 的 MPI 进程上界。
已有部分 CTest 属性会把 OMP 改为 2，加上主机后台负载，仍需实测负载是否达标。
三个 highmem 用例复用 `chipcae_highmem` 锁；独立 JUnit 断言即使 CTest 失败也执行，
要求至少三个 testcase、包含三项指定验收名，且 skipped/failure/error 均为零。
b1、b2、c 独立继续执行并保留退出码和墙钟时间；构建错误仍使工作流失败。

checkout 后立即后台采样，每 10 秒将 epoch 时间和 `sysctl -n vm.loadavg` 写入
`$RUNNER_TEMP/loadavg.log`，PID 同存 RUNNER_TEMP。always 清理停止采样并复制到
`build/loadavg.log`，要求有效、非空、有限的样本，highmem mandatory 起止标记窗口内的
一分钟负载最大值 ≤12；全 job 峰值另作信息记录。
日志打印构建、各次 CTest（含 FVM 成败两条路径）、整个配置/构建/测试窗口的墙钟秒数，
以及每项 highmem/FVM 耗时。持久工作区的旧报告（含 FVM）在开始时清除。
CTest 自身逐项输出已完成测试的耗时；即使 JUnit 缺失或损坏，该输出仍可用于排查。
always 上传 `build/junit-highmem.xml`、`build/junit-fvm-acceptance.xml`、
`build/junit-mpi.xml`、`build/junit-mpi-unlabeled.xml`（有 b2 时）、`build/junit-rest.xml`
及 `build/loadavg.log`，保留七天。

全局 concurrency group `mac-selfhosted` 不取消在跑任务；Mac 离线时等待此 runner 上线，
不切换到托管机。排队期限按 GitHub 默认规则，job 的 120 分钟超时从实际开始运行计算。
`Mac nightly tiers`（`mac-nightly-tiers.yml`）每天北京时间 03:00 或手动运行，复用同一
工具链、依赖检查及配置/构建步骤，以 `-L '^acceptance$' -j 2 --timeout 2400` 和
`-L '^perf$' -j 1 --no-tests=ignore` 分别测试，JUnit 保留七天，job 超时 150 分钟。
两个工作流共享 `mac-selfhosted`，避免同时加载 Mac；均不接 PR 事件。
现有单 runner 也使它与 Mac heavy 不会同时执行。Mac highmem 已开 ECAD、仍不开 OCCT；
其余段所需 PyYAML/SciPy/VTK 等依赖和已知 Mac 编译可移植问题另卡处理。

本工作流 Mac 验收 **未执行**，不能以本地 fixture 通过替代。首席运行后在 PR 记录：
本分支 `workflow_dispatch` 的可点击 Actions 链接；合入后再补 main schedule/dispatch
的同等链接与证据。两次均需依赖全 OK、上述注册/可执行文件/Python 检查、七项 FVM 的
CTest **Passed** 和严格 JUnit 零 skipped/failure/error、各项及该步墙钟秒数，并确认每项
仅在 mandatory 分区运行一次。实测与 main `03fd1ed` 的六项历史耗时比较：thermal
0.48 s、thermal_cut 0.82 s、thermal_np2 0.47 s、elastic 2.34 s、bimetal 64.79 s、
elastic_np2 1.95 s；历史 E2E 为 SKIP 0.07 s，不算通过，本地约 97 s 仅供时长参考。
还需 highmem 三项 `cutbim_cut_bimetal`、`solve_column_gmg_fcbga`、
`solve_column_gmg_fcbga_scaling` Passed 且 Skipped=0、三项耗时与
271.17/285.05/400.58 秒的比较、总墙钟、mandatory 窗口负载峰值 ≤12、六类 artifact、
实际 b2 名单/rank 审计，以及 b/c 通过/失败/跳过
对比历史 JUnit 494 项（406 通过、30 运行失败、58 跳过，另 20 项未编出）。
PR 开出时由首席助理通知 Zhiwei，合入时再次通知；托管 `CI / ci-ok` 独立记录，
仅在 `ci-ok` 绿时合入。

当前分支 Mac、合入后 main Mac、托管 `CI / ci-ok`、通知均为 **未执行**。
任何真实 FVM Failed（非 SKIP）立即升级求解器所有者，INFRA 不改断言、容差、TIMEOUT
或 `SKIP_RETURN_CODE`；下载/依赖失败或超出现有 120 分钟也须报告。按 PR #290 首席裁定，
求解器已会签移除越界测试，继续以 head `558053d` 为基础，仅改本工作流与 CI 文档。

本卡不新增测试源码或 CTest 注册；工作流改动由维护者手动检查并记录结果：

1. 在装有 PyYAML 的本地检查环境解析工作流（不要求 Mac runner 安装 PyYAML）：
   `python3 -c "import yaml; yaml.safe_load(open('.github/workflows/mac-highmem.yml'))"`。
   对 YAML 中每个 `run` 块执行 `bash -n`；确认无 PR 触发或 secrets 引用，
   `git diff origin/main -- .github/workflows/ci.yml` 为空，净改动只有本工作流与本文档。
2. 以配置后的 CTest JSON 检查分区发现脚本输出：七项 FVM 不进 b2/c，其他测试保持原分区，
   两个 `_np2` 仍参与 rank 审计；b2 为空时 c 仍排除七项。用临时 JSON 将一个 `_np2`
   命令设为超过 4 ranks，确认 N 降至 1，验证后保留实际配置的输出作为运行证据。
3. 在临时目录执行工作流原有 JUnit 断言：恰好七名且全部成功的报告须通过；缺失、损坏、
   空报告、缺名、多名、重名、大小写变化或任意层级含 skipped/failure/error 均须失败。
   这些临时检查不替代 Mac 上真实生成的 JUnit，也不改测试断言或门值。
4. 确认 FVM 步骤的条件为 `!cancelled() && steps.selection.outcome == 'success'`，
   两个 JUnit 断言仍为 `always()`；highmem 失败后 FVM 仍能报告自身结果，整个 job 仍失败。
   检查实际负载解析脚本只对 highmem MARK 窗口应用 ≤12 门值，并与基线脚本比较；
   分支和 main 的数值、耗时与负载验收仍按上文要求分别留证。
