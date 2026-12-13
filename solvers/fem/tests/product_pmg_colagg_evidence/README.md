# Product fem_vem.solid / pmg_colagg evidence

The product dispatch uses the existing `colgmg_highar` two-level component.
The implementation name follows the architect's 2026-12-12 11:30 erratum to
I22 §7; `variant=colgmg_highar` is diagnostic text, outside the result contract.
No component algorithm, schema, public interface, tolerance or iteration budget
is changed.

The 2026-12-12 M3-LS ruling U-20261212-062 authorizes continuation after the
earlier driver failure: acceptance item 3 gates mechanics reason, true residual,
iterations, C7/C8 and the thermal Dot2 residual. The driver's overall verdict
and C1/C2/W1/C9 are outside this card's gates. Existing implementation and
acceptance tests are retained without rewriting history.

## Current acceptance: completed Mac measurement and owner disposition

The binding 2026-12-13 linsolve acceptance U-20261213-020 / -021 / -022
accepts the real-board-resolution coarse-LU memory/time check. The earlier
CodeBuddy MUST is **resolved by completed measurement and M3-LS acceptance**;
it requires no code repair. The lead's 08:25 disposition records deletion of
`482.hold`. Normal CI, including `ci-ok`, remains the merge gate.
The queued-run, missing-measurement and blocking-hold statements in the
historical sections below describe earlier revisions and are superseded by
this acceptance.

The approved [Mac run 48979979704](https://github.com/dzw05/chipcae/actions/runs/48979979704)
completed successfully with monitored exit code 0. Product revision:
`21f34840bf692392dc19cf5b485d4d0000dbc3d8`; evidence revision:
`c035c4b08913b2eec75028546eec01b9866e8c0a`. Raw artifact directory:
`mac-pr482-run-48979979704/mac-pr482-coarse-lu-48979979704/` under the
external task logs. The numbers below were checked against `coarse.jsonl`,
`run.log`, `run.log.resources.json`, `output/io_stats.json`, `exit-code.txt`,
`preflight.txt`, `host.txt` and the two revision files, rather than relying
on `summary.md`. No input data or output fields are copied into this README.

Host: Apple M4, 24 GiB, macOS 27.2.1. The synthetic board uses
`nx0=16 ny0=12 L=2`, giving the required 64×48 in-plane resolution. The owner
verified that its inputs match the prior box trial byte for byte. Preflight
load was 5.28 (at most 6), and free + inactive + speculative pages provided
about 10.5 GiB (at least 4 GiB). The resource monitor recorded no stop.

| Measurement | Raw result | Existing acceptance |
| --- | --- | --- |
| Coarse matrix dimension / nonzeros | 62,571 / 4,937,631 | Recorded at required resolution |
| LU factor nonzeros / allocated nonzeros | 21,046,681 / 21,046,681; fill ratio 4.26 | Recorded |
| Coarse LU setup time | Hook 1.413001708 s; product diagnostic 1.413265875 s | Recorded; no separate time threshold |
| RSS before / after coarse LU | 4914.0625 / 5238.53125 MiB; increase 324.46875 MiB | Recorded |
| Peak RSS: wait4 / product / I/O stats | 5431.125 / 5320.75 / 5426.203125 MiB | Each at most 15360 MiB: pass |
| Mechanics PC / levels / variant | pmg_colagg / 2 / colgmg_highar | Explicit requested solver: pass |
| Mechanics reason / iterations / restarts | 2 / 25 / 0 | Positive reason, at most 500 iterations: pass |
| Mechanics true relative residual | 6.4833084125637297e-13 | At most 1e-12: pass |
| Operator complexity / setup / solve | 1.0685295447421725 / 2.710846708 s / 4.847084375 s | Recorded |
| Thermal Dot2 relative residual | 4.1801436953932099e-13; verdict=pass | At most 1e-12: pass |
| Thermal double-precision residual | 6.5835188415046186e-13 | Diagnostic only |

`git diff --name-only 21f34840 HEAD` contains only this README. Product,
component, tests and inputs are unchanged, so the accepted measurement remains
applicable. The existing 4/8/16 refinement results (14/15/18 iterations,
ratio 1.2857142857142858 at most 1.5), C7/C8 and bit-identical gamg/boomeramg
dataset digests remain recorded below; no thresholds, assertions or gates
were changed to obtain acceptance.

Ruling dispositions retained without code changes:

- 17:19 and 18:41: remain within the brief and preserve all gates; the
  previously implemented live-PC check and contract comment are retained.
- 21:08, 21:29 and 21:50: live-PC `PCGetType` / `PCMGGetLevels`, product-side
  `KSPSetOperators` and U-20261212-094's four findings (residual source,
  unsuccessful-solve rejection, coordinate matching and C++20 headers) are
  **已裁定，未改**.
- 07:26: retain record-only cut support, its existing failure diagnostics
  and displacement/no-output/no-fallback assertions: **已裁定，未改**.
  Only README/evidence changes are made, preserving the measured product.
- U-20261213-020 / -021 / -022 and 08:25: record the accepted measurement
  and lead's hold removal above. No further Mac run or code-fix round is
  required by that finding. The setup-RSS `nan` and METIS-unavailable thermal
  partition fallback are recorded nonblocking follow-up items in W3/W5.

### Fresh box verification on `9df64b3f`

On 2026-12-13 00:30 UTC, the default Release build with warnings as errors
passed (`ninja: no work to do`). Only the two related tests ran: **2/2 passed**,
zero failures/skips, **14.67 s** wall time (`solve_product_thermoelastic`
2.09173 s; `solve_product_cli` 12.5454 s). Pinned clang-format **23.1.5**
passed on the product source and C++ test. `git diff --check` passed.

Both preflights met the unchanged load/memory start gates. Plain tool names
used the task shim first on PATH, build parallelism 2, test parallelism 1
and one OpenMP/OpenBLAS thread. Only this README changes; source, test,
component and brief hashes match the reviewed head. No full CTest suite ran.

```sh
cmake --build build-release --parallel 2
ctest --test-dir build-release -j1 --output-on-failure \
  -R '^(solve_product_cli|solve_product_thermoelastic)$'
clang-format --dry-run --Werror solvers/fem/src/product_thermoelastic.cpp \
  tests/solve/product/test_thermoelastic.cpp
git diff --check
```

External logs use the card prefix plus `accepted-mac-`: `baseline.json`,
`release-build.log`, `related.log` / `.xml`, `ctest-output.log`,
`build-preflight.log`, `test-preflight.log`, `cli-dependencies.log`,
`format.log` and `verification.json`.

## Historical review evidence check on `fbc58d33`

The latest CodeBuddy MUST identifies a valid outstanding acceptance item:
real-board-resolution coarse-LU dimension, factor nonzeros, factor time and
memory are still unproven. The binding 18:41, 21:08, 21:29 and 07:26 rulings
assign that measurement to pre-merge M3-LS acceptance and permit only
README/evidence commits. As a code MUST it is **已裁定，未改**; the acceptance
item is **pending, not waived or complete**. No source or test change is
authorized by this finding, and **`482.hold` remains blocking**.

A fresh read-only GitHub API check at **2026-12-12 23:59 UTC** found
[approved Mac run 48979979704](https://github.com/dzw05/chipcae/actions/runs/48979979704)
and job `150650325194` still `queued`, both with null conclusion. The job
has no steps or logs, and the run has no artifacts. There is no completed
measurement to record or present for M3-LS acceptance. The ruling retains
product revision `21f34840`; `git diff --name-only 21f34840 HEAD` contains
only this README. No replacement measurement or workflow action was taken.
The 4×4–16×16 results below do not satisfy this outstanding measurement.
Passing `ci-ok` also does not release the separate acceptance hold.

Fresh box verification on 2026-12-13 00:08 UTC: the default Release build
with warnings as errors passed; the two related tests passed **2/2**, zero
failures/skips, **15.02 s** wall time (thermoelastic 2.27 s; CLI 12.69 s).
Pinned clang-format **23.1.5** passed on the product source and C++ test.
The commands below used the task shim first on PATH, build parallelism 2,
test parallelism 1 and one OpenMP/OpenBLAS thread. Only these tests ran.
Source, tests, component, interfaces, assertions, thresholds and gates are
unchanged. External evidence uses the card prefix plus `acceptance-recheck-`:
`github.json`, `baseline.json`, `release-build.log`, `related.log` / `.xml`,
`ctest-output.log`, build/test preflight logs and `verification.json`.

```sh
cmake --build build-release --parallel 2
ctest --test-dir build-release -j1 --output-on-failure \
  -R '^(solve_product_cli|solve_product_thermoelastic)$'
clang-format --dry-run --Werror solvers/fem/src/product_thermoelastic.cpp \
  tests/solve/product/test_thermoelastic.cpp
git diff --check
```

## Historical owner ruling: 2026-12-13 07:26 on `4a92b68a`

The binding linsolve owner ruling U-20261213-003 / U-20261213-004 in
`pr482.md`, delivered inline, retains this head and permits only README or
evidence commits after it. **Code MUST=0; no further code-fix round.**
The earlier live-PC, product-side `KSPSetOperators` and U-20261212-094
dispositions below remain **已裁定，未改**.

The cut-column failure-message finding is also **已裁定，未改** under
07:26 item 2. The brief's record-only cut policy allows a supported input
to fail convergence with the existing explicit solver-contract diagnostic
(`reason`, `iterations`, `true_residual`, `pc=pmg_colagg`). Only a component
prerequisite rejection requires `pmg_colagg unsupported:`. Requiring that
prefix for every cut failure would conflate these two causes. The existing
tests retain the displacement-error gate, no-displacement-on-failure and
no-fallback assertions; their messages and thresholds are unchanged.

**The real-board-resolution coarse-LU measurement remains unproven and
`482.hold` remains blocking.** The current CodeBuddy finding correctly
identifies the missing coarse dimension, factor nonzeros, factor time and
memory. Its classification as a code MUST is **已裁定，未改** under the
18:41, 21:08 and 21:29 rulings; completing the measurement and obtaining
M3-LS acceptance remain required before merge.

Read-only GitHub API checks at 2026-12-12 23:33 UTC found the approved
[Mac measurement run 48979979704](https://github.com/dzw05/chipcae/actions/runs/48979979704)
still `queued`, with no conclusion. Its job `150650325194` was also
`queued`, with no steps or logs, and the run had no artifacts. There are
therefore no new measurement numbers or completed Mac evidence to record.
The 07:26 ruling retains product revision `21f34840` for that run; the diff
from it to `4a92b68a` contains only this README, so the ruling allows that
measurement to apply to this head. No Mac command, workflow dispatch,
rerun, cancellation or additional 64×48 box trial is performed here.
CI `ci-ok` and M3-LS acceptance are both required; neither queued status
nor this evidence commit releases the hold.

### Verification on `4a92b68a`

The Release default build with warnings as errors passed (`ninja: no work
to do`). The final related selection passed 2/2, zero failures/skips,
14.69 s wall time: `solve_product_thermoelastic` 2.06455 s and
`solve_product_cli` 12.6019 s. The C++ test retains six passing acceptance
cases. The analytic colagg result remains 14 iterations, product relative
residual 4.2202744707388197e-13, independent relative residual
4.2203271411348275e-13 and displacement error 6.5451116748604932e-14.
Cut orders 1 and 2 both succeed, with displacement errors
7.9999723656512278e-14 and 4.4403457480341464e-14 respectively.

The initial selection passed the C++ test but failed to launch the CLI
because the existing HDF5 runtime directory was missing from
`LD_LIBRARY_PATH`. Restoring that directory resolved all dependencies in
`ldd`; the same two tests then passed without source or test changes.
Both the initial failure and the final results are preserved in the logs.

Build preflight recorded load 5.912109375 and MemAvailable 7624040 KiB;
final test preflight recorded load 5.7236328125 and MemAvailable
6869780 KiB. Plain command names used the task shim first on PATH, build
parallelism 2, test parallelism 1 and one OpenMP/OpenBLAS thread. Only the
two related tests ran; no full CTest suite or additional numerical trial
ran. Pinned clang-format 23.1.5 and `git diff --check` passed. Production,
test, component and brief hashes remain unchanged.

```sh
cmake --build build-release --parallel 2
ctest --test-dir build-release -j1 --output-on-failure \
  -R '^(solve_product_cli|solve_product_thermoelastic)$'
clang-format --dry-run --Werror solvers/fem/src/product_thermoelastic.cpp \
  tests/solve/product/test_thermoelastic.cpp
git diff --check
```

External logs use the card prefix and `ruling-0726-`: `release-build.log`,
`build-preflight.log`, `test-preflight.log`, `final-test-preflight.log`,
`related.log` / `.xml` (initial loader failure), `final-related.log` / `.xml`,
`loader-ctest-output.log`, `ctest-output.log`, `cli-dependencies.log`,
`github.json`, `baseline.json`, `format.log` and `verification.json`.

## Historical owner ruling: 2026-12-12 21:29 on `21f34840`

The binding linsolve owner ruling in `pr482.md`, delivered inline to this
round, confirms **code MUST=0** and directs CI and final review without
another code-fix round. Its dispositions remain binding:

- Live-PC `PCGetType` / `PCMGGetLevels`: **已裁定，未改** under the 21:08
  architect ruling and U-20261212-108. Preserve the actual two-level PCMG
  check and its fail-closed behavior.
- Product-side `KSPSetOperators`: **已裁定，未改** under owner item 3.
  The product passes `input.A = petsc.matrix`; component `configure` calls
  `KSPSetOperators(ksp, in.A, in.A)` at `colgmg_highar.cpp:296`.
- Residual source, unsuccessful-solve rejection, coordinate matching and
  C++20 headers: **已裁定，未改** under U-20261212-094.

**Pre-merge acceptance is still unproven; `482.hold` remains blocking.**
The current CodeBuddy finding correctly identifies missing real-board-resolution
coarse-LU dimension, factor nonzeros, factor time and memory. Its treatment as
a code MUST is **已裁定，未改** under the 18:41 and 21:29 rulings; the
measurement itself remains required. Zhiwei's 20:27 Mac-measurement and
20:30 workflow approvals do not constitute measurement results. The approved
Mac measurement must be completed, recorded and accepted by M3-LS before merge.
Both CI `ci-ok` and that acceptance are required; passing CI does not release
`482.hold`. No Mac command, workflow change or additional 64×48 box trial is
performed in this round. No source, component, interface, test, assertion,
expected count, threshold or gate is changed.

### Owner-ruling verification on `2b315a4d`

The Release default build with warnings as errors passed (`ninja: no work to
do`). Only `solve_product_thermoelastic` and `solve_product_cli` ran: 2/2
passed, zero failures/skips, 15.96 s wall time (2.68957 s / 13.026 s).
The C++ suite retains six passing acceptance cases. The analytic colagg case
reports 14 iterations, product relative residual 4.2202744707388197e-13,
independent relative residual 4.2203271411348275e-13 and displacement error
6.5451116748604932e-14.

Both commands waited for the unchanged start gates. Build preflight recorded
load 2.84521484375 and MemAvailable 5683456 KiB; test preflight recorded load
5.7666015625 and MemAvailable 7011212 KiB. Plain command names used the task
shim first on PATH, build parallelism 2, test parallelism 1 and one
OpenMP/OpenBLAS thread. No full CTest suite or additional numerical trial ran.
Pinned clang-format 23.1.5 and `git diff --check` passed. Production, test,
component and brief hashes match the reviewed revision.

```sh
cmake --build build-release --parallel 2
ctest --test-dir build-release -j1 --output-on-failure \
  -R '^(solve_product_cli|solve_product_thermoelastic)$'
clang-format --dry-run --Werror solvers/fem/src/product_thermoelastic.cpp \
  tests/solve/product/test_thermoelastic.cpp
git diff --check
```

External logs use the card prefix: `ruling-2129-release-build.log`,
`ruling-2129-preflight.log`, `ruling-2129-test-preflight.log`,
`ruling-2129-related.log` / `.xml`, `ruling-2129-ctest-output.log`,
`ruling-2129-format.log` and `ruling-2129-verification.json`.

## Historical architect ruling: 2026-12-12 21:08 on `21f34840`

The binding `ARCHITECT RULING pr482.md` was delivered inline to this fix
round and checked against the handoff copy. Its 21:08 section is reproduced
below so review does not depend on access to an external ruling file.
The complete ruling file's SHA256 at delivery is
`30c34a9c3c20089d81a5ffc412620cd2a77b14eff86390fc470dec7f34446888`.

> ## 2026-12-12 21:08 架构师裁定（PR #482 20:23 must-cycle-limit 升级）
>
> 对象：头 21f34840。CodeBuddy（审查记录 Codex）唯一 MUST：简报判定契约第 1 条（briefs/solve-ls-femvem-pmg-colagg-product.md:57）写「pc_used 在组件成功返回后由实现直接赋值，不经 PCGetType」，而代码在 solve_colgmg_highar 返回后用 PCGetType/PCMGGetLevels 核对实际 PC，不是 2 层 PCMG 就报错。
>
> 裁定：该 MUST 不成立，不改代码。
>
> 1. 代码是按 M3-LS 12-12 18:45 [U-20261212-108] 裁定做的：求解后读实际 PC，只有 PCMG 且 2 层才写 pc_used="pmg_colagg"、levels=2，否则失败关闭。该裁定晚于简报，且是针对同一处的 owner 裁定。
> 2. 对外行为不变：成功时 pc_requested 与 pc_used 仍都是 "pmg_colagg"；新增的只是实际 PC 不符时多一种失败关闭，比简报写法更严，不放宽任何门。:1128 的守卫 result.pc_used != *p.preconditioner 语义不变。
> 3. 简报第 57 行「不经 PCGetType」这一句由 [U-20261212-108] 取代，只涉及实现取证方式，不改名字、枚举、case、schema、结果字段。
> 4. 15:57 那次升级里的 ksp_residual 等 4 条，M3-LS 16:23 [U-20261212-094] 已逐条核为误报，维持。
> 5. 粗层 LU 实板分辨率内存/耗时仍是合入前验收项，Zhiwei 20:27 已批 Mac 实测、20:30 已批新增 Mac 工作流；未记录该测量前本 PR 不合入。门值、断言、期望不动。

CodeBuddy's sole MUST against `21f34840` is therefore **已裁定，未改**:
the later owner ruling supersedes the brief's prohibition on `PCGetType`.
The live-PC validation, component, interfaces, tests, assertions, expected
counts and thresholds are unchanged in this round. The four findings released
by U-20261212-094 remain **已裁定，未改**. Advisory nits do not change the
brief's diagnostic or record-only cut-support policies.

**Pre-merge acceptance remains unproven:** the ruling records Zhiwei's
approval of the Mac measurement at 20:27 and a Mac workflow at 20:30, but
approval does not supply coarse-LU dimension, factor nonzeros, factor time
or memory at real-board resolution. No Mac command or additional 64×48 box
trial is run in this round. The measurement must be recorded before merge;
CI `ci-ok` and the separate `482.hold` acceptance are both required.
Earlier approval-pending and review-status statements below describe their
historical revisions.

### Ruling-delivery verification

The Release default build with warnings as errors passed. Only
`solve_product_thermoelastic` and `solve_product_cli` ran: 2/2 passed, zero
failures/skips, 14.72 s wall time (2.13197 s / 12.5355 s). The C++ suite
retains six passing acceptance cases, including both wrong-live-PC rejection
checks. The analytic case still reports 14 iterations, product relative
residual 4.2202744707388197e-13 and independent relative residual
4.2203271411348275e-13.

After waiting for the unchanged start gates, test preflight recorded load
5.876953125 and MemAvailable 7044916 KiB. Plain build/test tool names used
the task shim first on PATH, build parallelism 2, test parallelism 1 and one
OpenMP/OpenBLAS thread. No full CTest suite or additional numerical trial ran.
Pinned clang-format 23.1.5 and `git diff --check` passed. Production, test,
component and brief hashes match the pre-fix revision.

```sh
cmake --build "$BUILD" --parallel 2
ctest --test-dir "$BUILD" -j1 --output-on-failure \
  -R '^(solve_product_cli|solve_product_thermoelastic)$'
clang-format --dry-run --Werror solvers/fem/src/product_thermoelastic.cpp \
  tests/solve/product/test_thermoelastic.cpp
git diff --check
```

External log basenames use the card prefix: `ruling-2108-release-build.log`,
`ruling-2108-preflight.log` and `ruling-2108-related.log` / `.xml`.
The external `ruling-2108/` evidence directory preserves the ruling snapshot,
provenance and final verification record.

## Historical live-PC fix: U-20261212-108 on `da2c2474`

The 2026-12-12 18:41 addition to `ARCHITECT RULING pr482.md` directs this
fix to follow M3-LS's U-20261212-108 disposition (18:45, final section of
`solve-ls-femvem-pmg-colagg-product-escalate.md`). It supersedes the brief's
direct-assignment policy for `pc_used`: after `solve_colgmg_highar` returns,
the product reads `KSPGetPC`, `PCGetType` and, for PCMG, `PCMGGetLevels`.
Only actual two-level PCMG authorizes `pc_used=pmg_colagg` and `levels=2`.
Any other type or level count returns
`Error{"vem/solver", "pmg_colagg: live PC is not 2-level PCMG"}` without a
Result or fallback. The call-site comment identifies the component's duty to
leave this hierarchy on the supplied KSP (`colgmg_highar.cpp:303-305`).

The existing live-PCMG/two-level assertion, all numeric assertions, expected
counts and gates remain unchanged. Two negative cases inside the existing
colagg acceptance case replace the solved PC through the existing internal
observer: PCNONE and three-level PCMG must both fail closed with the above
error. The colagg observer runs immediately after the component returns and
before the live-state check; the legacy-PC observation path is unchanged.
No component, public interface, solver constant, CLI test or CMake file changes.
The four findings cleared by U-20261212-094 are not reopened.

The same named ruling explicitly classifies the missing real-board-resolution
coarse-LU memory/time measurement as a **pre-merge M3-LS acceptance item,
not a code MUST for this fix round**. It requires a Mac measurement with
Zhiwei's approval; that approval is pending. This is a disposition of the
CodeBuddy finding, **not a waiver or a completed measurement**. No Mac run
or further 64×48 box trial is performed in this round.

**Status:** coarse-LU dimension, factor nonzeros, factor time and memory at
real-board resolution remain **not proven**, and this card is not claimed
fully accepted or ready to merge. Acceptance items 1–6 retain the historical
measurements below. Statements that a review MUST remained open in earlier
follow-ups describe their then-current disposition; U-20261212-108 governs
the present fix. The REVIEW-CAP/owner process and CI `ci-ok` merge gate remain
unchanged.

### Fix-round verification

Release with warnings as errors built successfully, including the default
build target. Only `solve_product_thermoelastic` and `solve_product_cli` were
run: 2/2 passed, zero failures/skips, 14.78 s (2.14715 s / 12.5997 s).
The C++ test retains its six acceptance cases. The unchanged analytic case
still reports 14 iterations, product relative residual
4.2202744707388197e-13 and independent relative residual
4.2203271411348275e-13.

Before the production change, the new negative cases failed against
`da2c2474` with `non-PCMG live PC fails closed without a Result` (CTest exit
8, 5/6 C++ cases passed). Both wrong-PC solves ran before that assertion.
An earlier invocation could not load PETSc; restoring the same dependency
library paths used by the preceding round resolved that invocation issue
before this red/green check. No loader workaround or source change was added.

The final test preflight recorded load 4.58447265625 and MemAvailable
4845016 KiB, satisfying the unchanged start conditions. Build/test commands
used plain tool names with the task shim first on PATH, build parallelism 2
and test parallelism 1. No full CTest suite or additional numerical trial was
run. Pinned clang-format 23.1.5 and `git diff --check` passed.

```sh
cmake --build "$BUILD" --parallel 2 --target \
  chipcae_test_product_thermoelastic chipcae_test_product_cli chipcae-solve
ctest --test-dir "$BUILD" -j1 --output-on-failure \
  -R '^(solve_product_cli|solve_product_thermoelastic)$'
cmake --build "$BUILD" --parallel 2
clang-format --dry-run --Werror solvers/fem/src/product_thermoelastic.cpp \
  tests/solve/product/test_thermoelastic.cpp
git diff --check
```

External log basenames use the same card prefix: `live-pc-build.log`,
`live-pc-release-build.log`, `live-pc-related.log` / `.xml`,
`live-pc-preflight.log`, `live-pc-red-build.log`, `live-pc-red.log` / `.xml`
and `live-pc-red-loader.log` / `.xml`. The external
`live-pc-final-verification.json` records hashes and commands.

## Historical architect ruling delivery on `11be2f6c`

`ARCHITECT RULING pr482.md`, updated 2026-12-12 17:19, was delivered inline
to this fix round. The external `ruling-pending.py --pr 482` check returns 1
(already delivered); the ruling does not need a copy inside the source tree.
External `ruling-delivery/ruling-check.json` preserves the full command and
ruling hashes alongside the ruling snapshots.

The ruling cites U-20261212-094's four cleared code findings: residual source,
rejection of unsuccessful component solves, coordinate matching and C++20
headers. They are already ruled false positives and receive no code changes
in this round. Only current in-scope MUSTs are considered; no gate, assertion,
expected count, interface or component is changed. The three-round extension
and its REVIEW-CAP/owner disposition remain pipeline responsibilities; this
fix does not extend that limit or change the waiting cards.

At that revision, delivery closed the OAI ruling-delivery finding but not the
CodeBuddy coarse-LU finding: the 11:30 erratum's measurement is explicitly
retained by U-20261212-094. The 17:19 ruling supplies no waiver of that check.
The historical resource stops below remain evidence of an unproven check.

The last 64×48 resolution check stopped on the box available-memory condition
before coarse setup. The original records below are retained; the current
disposition above supersedes their review-status conclusions.

## E2E driver not yet adapted to fem_vem (card A)

The prescribed temporary card-A harness reports overall `verdict=fail`.
Its C2/W1 checks require FVM cell-center method strings and an `fvm.solid`
residual event. Its PC audit reads only `FVM_LINEAR`, ignores the actual
`VEM_LINEAR` request/observation and compares the thermal `gamg` against the
mechanical `pmg_colagg` request. C1/C2/W1/C9 are false. Driver adaptation belongs
to card A; neither `tools/vv/real_case_e2e.py` nor the temporary harness is
changed here. These observations do not establish real-board E2E acceptance.

The component uses a true relative residual gate of 1e-12, a total budget of
1000 CG iterations and its existing restart limit. Acceptance separately requires
at most 500 reported iterations and independently recomputed relative residual
at most 1e-12. The product's existing `kResidualDoor=1e-7` is an internal guard
and provides no evidence for the 1e-12 acceptance gate. Case
`solver.linear.rtol` and `max_iter` are not read by this mechanics path.

Each MPI rank solves the complete serial AIJ system on `PETSC_COMM_SELF`.
The np1/np2 check tests redundant result consistency, not parallel scalability.
Zero RHS retains `pc_used=none` and bypasses the component. Unsupported inputs
return the component's reason without a Result or a fallback.

## Environment and commands

Linux box, Release, GCC 14, MFEM 4.10.0, PETSc 3.24.3 with hypre 3.2.1,
parallel HDF5, one OpenMP/OpenBLAS thread. Baseline: `d35818f3`.
Set `LOG_DIR` to the external task log directory, `EVIDENCE_DIR` to its card
`*-evidence/` subdirectory and `BUILD` to the Release build directory;
generated inputs and output fields are kept outside the repo.
All build/test tools use the task shim first on PATH and at most two build jobs.
Measurements start only with load at most 6 and MemAvailable at least 4 GiB;
the per-process RSS limit is 4096 MiB.

```sh
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCHIPCAE_ENABLE_MFEM=ON -DCHIPCAE_ENABLE_PETSC=ON \
  -DCHIPCAE_ENABLE_MPI=ON -DCHIPCAE_ENABLE_ECAD=ON \
  -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_JSONCONS=ON \
  -DCHIPCAE_MATERIAL_ENABLE_PYTHON=OFF -DCHIPCAE_WARNINGS_AS_ERRORS=ON \
  -DCMAKE_PREFIX_PATH="$DEPS_PREFIXES" -DCMAKE_MODULE_PATH="$PETSC_FINDERS" \
  -DMFEM_DIR="$MFEM_CONFIG_DIR" -DHDF5_ROOT="$HDF5_PREFIX" \
  -DPython3_EXECUTABLE="$PYTHON" \
  -DCHIPCAE_REGION_UNION_MAIN_EXECUTABLE="$REFERENCE_SOLVER" \
  -DCHIPCAE_REGION_UNION_COMPARISON_BASE=d35818f3
cmake --build "$BUILD" --parallel 2 --target \
  chipcae_test_product_thermoelastic chipcae_test_product_cli \
  chipcae_test_product_vem_copper chipcae_test_product_closed_loop \
  chipcae_test_colgmg_highar chipcae_test_colgmg_highar_wire \
  chipcae-import chipcae-solve
ctest --test-dir "$BUILD" -j1 --output-on-failure \
  -R '^(solve_product_(thermoelastic|cli|vem_copper|closed_loop)|solve_colgmg_highar_(maps|rbm|rap_spd|analytic|ar_scan|wire_.*)|iotmc_thermo_mech_chain|iosp_product_io_stats)$'
```

The actual I/O stats test name is `iosp_product_io_stats` (the brief calls it
`io_stats_product_run`, its directory name). The unrelated PieceUnion cache
arguments only satisfy its existing configure-time reference requirement.

## Acceptance results

| Check | Result |
| --- | --- |
| Clean `d35818f3` baseline regression | 16/16 passed, 531.32 s |
| New acceptance before implementation | Both CTest entries failed on the old unconditional rejection |
| New acceptance after implementation | 2/2 passed, 14.63 s; C++ checks 6/6 |
| Hex27 analytic solve | reason 2, 14 iterations, 0 restarts, displacement error 6.5451116748604932e-14 |
| Hex27 product / independently accumulated relative residual | 4.2202744707388197e-13 / 4.2203271411348275e-13 |
| Hex27 component relative residual | 4.2197859288788629e-13 |
| Wrong essential count / insufficient free column support | Both reject with `vem/solver`, `pmg_colagg unsupported`, and the exact component reason |
| Zero RHS / invalid PC | Pass; zero RHS observes `none` |
| Coupled CLI displacement error | 6.4899152953750916e-14; requested and used PC both pmg_colagg |
| Cut order 1 / order 2 | Both succeed; displacement errors 7.9999723656512278e-14 / 4.4403457480341464e-14 |
| 4×4 np1 repeats C7 / np1–np2 C8 | Both true; C8 uses the existing 1e-8 relative tolerance |
| Overall card-A E2E verdict | FAIL: C1/C2/W1/C9; outside this card's file scope |
| 4/8/16 refinement / ratio at most 1.5 | Pass: 14 / 15 / 18 iterations; 18/14 = 1.2857142857142858 |
| Prescribed regression after implementation | 16/16 passed, 667.92 s; full repository suite reserved for CI |
| boomeramg comparison / before–after PC digests | Comparison recorded below; gamg and boomeramg dataset hashes both bit-identical |
| Architect's additional coarse-LU check at real-board in-plane resolution | Passed: Mac run 48979979704, accepted by U-20261213-020; coarse dimension 62,571, factor nonzeros 21,046,681, LU 1.413 s, peak RSS 5431.125 MiB |

4×4 board mechanics measurements (2673 matrix rows, including six essential
rows; 397496 fine nonzeros):

| Run | reason / iterations / restarts | Product relative residual | Component relative residual | Independent row accumulation | setup s | solve s | peak RSS MiB |
| --- | --- | --- | --- | --- | --- | --- | --- |
| np1 r1 | 2 / 14 / 0 | 3.943413461251265e-13 | 3.5913238373604985e-13 | 3.2972676211730977e-13 | 0.017797306 | 0.058043608 | 62.421875 |
| np1 r2 | 2 / 14 / 0 | 3.943413461251265e-13 | 3.5913238373604985e-13 | 3.2972676211730977e-13 | 0.016185710 | 0.055803596 | 62.4609375 |
| np2 r1 (max timing/RSS across ranks) | 2 / 14 / 0 | 3.9695066573180007e-13 | 3.4767414141757089e-13 | 3.102166326819144e-13 on both ranks | 0.023806687 | 0.060784644 | 64.0078125 |

Every run has coarse dimension 411, coarse nonzeros 27231, coarse factor
nonzeros 34831 and operator complexity 1.0685063497494314. The component's
API has no setup-stage RSS observation: that diagnostic is `nan`; its final
high-water mark is reported as `rss_after_solve_mib` and `peak_rss_mib`.
The external observer dumps the unchanged PETSc A/b/x after each outer solve;
the independent checker accumulates CSR rows in extended precision without
calling PETSc MatMult or the component residual routine. Its diagnostic I/O
is included in the displayed solve timings. All three product solves exited 0.
The harness's source stamp is `ba7bf29`; that is its driver checkout, not the
solver source. The solver is built from this card's `d35818f3` plus its in-scope
changes; no earlier unmerged implementation is stacked on this branch.

The np1 repeat driver digest is
`9921befeea3721f6f464452cb570e1fb03b869e75149cbbb051c3a0104be4c21`
on both runs. The np2 digest is
`90bdec38f9e383bb8d01feb03623224490ed34cdec5a1503dc066352747521d8`;
C8 compares fields with its existing tolerance rather than requiring this hash
to match np1. The resume reproduced these hashes, mechanics residuals and
14-iteration counts without changing the driver.

### Thermal Dot2 exit evidence

The resume enables the existing PETSc `-info :ksp` diagnostic. These values
come from `FVM_THERMAL_EXIT rho=...`, the thermal solver's Dot2 residual at
exit; `rho_double` is diagnostic only. No solver option changing tolerances,
preconditioners, restart limits or refinement is injected.

| 4×4 run | Dot2 relative residual | Double relative residual | Iterations | Restarts | Refinement steps | Exit verdict |
| --- | --- | --- | --- | --- | --- | --- |
| np1 r1 and r2 | 9.9905839807194728e-13 | 1.0492983268982436e-12 | 53 | 1 | 0 | pass |
| np2 r1 | 5.5501382649797084e-13 | 5.847238320903379e-13 | 50 | 1 | 0 | pass |

Both Dot2 residuals satisfy 1e-12. Thermal observes `gamg`, while mechanics
observes requested=used=`pmg_colagg`. Logs are the fresh card-A run's
`logs/solve_np1_r1.stdout.log`, `solve_np1_r2.stdout.log` and
`solve_np2_r1.stdout.log` under `runs/pmg-product-resume-4`.

### boomeramg comparison (record only)

Same generated board_4layer 4×4 case, np1, identical coordinates and point
ordering. The maximum relative displacement difference is
`max(abs(U_pmg-U_boomeramg))/max(abs(U_boomeramg))` over all point datasets;
the denominator is a global field scale, avoiding division by pinned zeros.

| Quantity | Value |
| --- | --- |
| boomeramg reason / iterations / product relative residual | 2 / 399 / 2.122029922380986e-12 |
| Maximum absolute displacement difference | 1.9893748789041887e-15 m |
| Maximum absolute boomeramg displacement | 7.120492680749357e-06 m |
| Maximum relative displacement difference | 2.7938725143030804e-10 |
| pmg_colagg / boomeramg warpage PV | 7.321612241336741e-06 / 7.321612240498015e-06 m |
| Absolute / relative warpage PV difference | 8.387252481076302e-16 m / 1.1455472108566352e-10 |

PV values use each product manifest's existing `warpage_pv` summary. This
comparison supplies no expected value or replacement convergence gate.

### Product mesh sequence

Same generated board_4layer geometry, materials and loads, levels=0, np1.
Each size was run twice by the unchanged harness. Values below are np1 r1;
both repeats satisfy the residual, iteration and RSS gates. Matrix rows include
the six essential rows. The independent residual uses extended-precision CSR
row accumulation on the captured assembled matrix, RHS and final solution.

| nx=ny | DOFs | Fine nnz | reason / iterations / restarts | Product relative residual | Component relative residual | Independent relative residual | setup s | solve s | Peak RSS MiB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 4 | 2673 | 397496 | 2 / 14 / 0 | 3.943413461251265e-13 | 3.5913238373604985e-13 | 3.2972676211730977e-13 | 0.016097820 | 0.054077361 | 62.58203125 |
| 8 | 9537 | 1542837 | 2 / 15 / 0 | 4.241531821680904e-13 | 3.605479123068636e-13 | 3.1812591346790587e-13 | 0.048765960 | 0.095604887 | 137.62109375 |
| 16 | 35937 | 6065497 | 2 / 18 / 0 | 6.3611554085122e-13 | 6.0323659635187543e-13 | 5.851398233854044e-13 | 2.021871276 | 6.937519633 | 436.7890625 |

Every mechanics residual is at most 1e-12, every iteration count is at most
500, every process remains below 4096 MiB, and iterations(16)/iterations(4)
is below 1.5. No restart limit, precision, parameter or mesh was adjusted to
obtain these results. The 8/16 thermal Dot2 residuals are respectively
3.5937554021653361e-13 / 9.2454118247969919e-13. The existing thermal algorithm
used one refinement step at 8; the mechanics component used zero restarts and
no added refinement throughout.

| nx=ny | Coarse dimension | Coarse nnz | LU factor nnz | Coarse factor s |
| --- | --- | --- | --- | --- |
| 4 | 411 | 27231 | 34831 | 0.001017439 |
| 8 | 1451 | 105631 | 199281 | 0.007154073 |
| 16 | 5451 | 416031 | 1079931 | 0.464763102 |

At 16, an external observer of the existing coarse `KSPSetUp` measured process
RSS 418.33984375 → 430.703125 MiB during LU, a 12.36328125 MiB increase;
allocated factor entries were 1079931. PETSc SeqAIJ's `MatInfo.memory` reports
zero in this build, so it is not used as a factor-memory measurement.
Solve times include matrix-capture I/O. Shared box load rose after the 16
measurement had started; those wall times are recorded without claiming
isolated performance or rerunning for a more favorable time.

### Historical additional resolution checks: resource stops

These trials and their review dispositions predate U-20261212-108. Their
measurements remain unchanged; the current disposition above governs the
outstanding pre-merge acceptance item.

The architect's 11:30 erratum additionally requires coarse-LU memory and time
at real-board in-plane resolution. The external existing research record
`research/linsolve/pr362-highar-alt/RESULTS.md` uses 60×44 as its RB-0
in-plane reference; the M3 Q10 resolution quoted by the B2 brief is 64×48.
For this check, the same synthetic board_4layer case was copied with only
nx/ny changed to 64×48, levels=0, np1. Its geometry, five-layer stack,
materials, loads, requested PC and solver constants were retained. This
exercises in-plane resolution only, not a real-board dataset or full stack.

| Observation | Value |
| --- | --- |
| Stop condition | Box MemAvailable 4184704 KiB = 4086.625 MiB, below 4 GiB |
| Largest observed process VmHWM | 4002920 KiB = 3909.1015625 MiB |
| Monitored runtime before termination | 64.38532284201938 s |
| Child exit / monitor exit | SIGTERM (-15) / 99 (resource stop) |
| Last completed thermal Dot2 / double residual | 4.1361725750449512e-13 / 8.1102067117486865e-13 |
| Completed coarse-LU record / mechanics diagnostic / displacement file | None / none / none |

The monitor terminated the run at the prescribed available-memory condition;
the observed process RSS had not reached 4096 MiB. There is no completed
coarse `KSPSetUp` observation, so coarse dimension, factor memory and factor
time at this resolution are not proven. The whole-process high-water mark
does not isolate LU memory, and no attribution to LU is made. No retry,
smaller replacement mesh, parameter change, algorithm change or Mac run was
attempted in that implementation round after the stop. The existing brief
records timings without a separate seconds threshold; no new time gate or
time-pass claim is introduced.

Evidence: `resume-real-plane-64x48.log` and its `.log.resources.json` report;
generated inputs/output stay in external `*-evidence/real-plane-64x48/`.
The missing check and resource stop require M3-LS/architect disposition.

#### Review follow-up on `80ab0f3b`

The review requested completed 64×48 coarse-LU measurements or an explicit
waiver before merge. A fresh Release run reused the exact same generated
case, profile, coarse-setup observer and resource monitor. Only the output
and log destinations changed; the previous evidence was preserved. Neither
the mesh, solver settings, component, tests nor resource limits changed.

| Observation | Value |
| --- | --- |
| Stop condition | Box MemAvailable 4158204 KiB = 4060.74609375 MiB, below 4 GiB |
| Largest observed process VmHWM | 4103132 KiB = 4006.96484375 MiB |
| Monitored runtime before termination | 65.75697264898918 s |
| Child exit / monitor exit | SIGTERM (-15) / 99 (resource stop) |
| Last completed thermal Dot2 / double residual | 4.1361725750449512e-13 / 8.1102067117486865e-13 |
| Completed coarse-LU record / mechanics diagnostic / displacement file | None / none / none |

The monitor again stopped the process before a completed coarse setup record.
These observations do not measure LU factor memory or time and do not close
the review MUST. No further numerical run was started after this resource
stop. No explicit M3-LS/architect waiver is available; merge remains blocked
on completed measurements within the existing gates or that ruling.

The follow-up command is the additional-resolution command below with
`PRODUCT_COARSE_METRICS` and `--out` under
`$EVIDENCE_DIR/review-real-plane-64x48/`, and monitor log
`$LOG_DIR/review-real-plane-64x48.log` (same card prefix). Its
`.log.resources.json` records the stop; `review-real-plane-64x48/verification.json`
records missing coarse/mechanics/output evidence, the source SHA and hashes
of the executable, observer and input files.

The Release target build succeeded. The requested related-test command
`ctest --test-dir "$BUILD" -j1 --output-on-failure -R '^(solve_product_cli|solve_product_thermoelastic)$'`
passed 2/2 tests, 0 failures, in 14.72 s; no other CTest selection was run in
this follow-up. External logs (same card prefix) are `review-build.log`,
`review-related.log`, `review-related.xml` and `review-real-plane-64x48.log`.
Pinned clang-format 23.1.5 `-i` followed by `--dry-run --Werror` was clean on
the existing implementation and C++ acceptance file, with no source diff.

#### Confirmed-MUST follow-up on `f252161a`

The required 64×48 check was attempted again with the original case/profile,
Release executable, coarse observer and resource monitor. The executable,
observer and input SHA256 values match the preceding follow-up; the reused
monitor's hash is also recorded. Only output/log and MPI temporary destinations
changed. The monitor's load, available-memory and per-process RSS gates were
retained. No solver parameter, mesh, algorithm or test was changed.

| Observation | Value |
| --- | --- |
| Preflight 1-minute load / MemAvailable | 5.77587890625 / 4557524 KiB = 4450.70703125 MiB |
| Stop condition | Box MemAvailable 4095688 KiB = 3999.6953125 MiB, below 4 GiB |
| Largest observed process VmHWM | 109392 KiB = 106.828125 MiB |
| Monitored runtime before termination | 1.7317103419918567 s |
| Child exit / monitor exit | SIGTERM (-15) / 99 (resource stop) |
| Completed thermal exit / coarse-LU record / mechanics diagnostic / displacement file | None / none / none / none |

The trial waited for the prescribed start conditions; an additional wait for
8 GiB of available memory did not obtain that headroom. It then started under
the original gates, and the monitor stopped it when box memory fell below
4 GiB. The process peak is not an LU-memory measurement. This run provides
no coarse factor dimension, memory or time and does **not** close the MUST.
No further numerical trial was started after this stop.

The current M3-LS ruling U-20261212-062 explicitly retains the architect's
additional-resolution requirement. It is not a waiver. No new explicit
waiver is available; merge remains blocked on a completed check within the
existing gates or an explicit M3-LS/architect disposition of that requirement.

The command is the additional-resolution command below with
`PRODUCT_COARSE_METRICS` and `--out` under
`$EVIDENCE_DIR/confirmed-must-real-plane-64x48/`, and monitor log
`$LOG_DIR/confirmed-must-real-plane-64x48.log` (same card prefix). Its
`.log.resources.json` records the stop. The trial directory's `preflight.json`
and `verification.json` record the source SHA, start observations, executable,
observer, monitor and input hashes, and missing completion records. The
resource-wait logs preserve the scheduling observations.

The Release target build succeeded. The requested related-test command above
passed 2/2 tests, 0 failures, in 19.88 s (thermoelastic 3.89 s, CLI 15.93 s).
No other CTest selection or full suite was run. Pinned clang-format 23.1.5
`-i` followed by `--dry-run --Werror` was clean on the existing implementation
and C++ acceptance file, with no source diff. External logs (same card prefix)
are `confirmed-must-build.log`, `confirmed-must-related.log`,
`confirmed-must-related.xml`, `confirmed-must-resources-wait.log`,
`confirmed-must-headroom-wait.log` and `confirmed-must-real-plane-64x48.log`.

#### Scope-limited MUST follow-up on `1f0bf1d4`

The unchanged 64×48 case/profile, Release executable, coarse observer and
resource monitor were used for one further trial after the scoped regression.
Their SHA256 values match the preceding confirmed-MUST attempt. Only external
output/log and MPI temporary destinations changed. The monitor retained the
load, available-memory and per-process RSS gates.

| Observation | Value |
| --- | --- |
| Invocation preflight 1-minute load / MemAvailable | 3.57763671875 / 7728556 KiB = 7547.41796875 MiB |
| Stop condition | Box MemAvailable 4174796 KiB = 4076.94921875 MiB, below 4 GiB |
| Largest observed process VmHWM | 1198816 KiB = 1170.71875 MiB |
| Monitored runtime before termination | 50.50467602798017 s |
| Child exit / monitor exit | SIGTERM (-15) / 99 (resource stop) |
| Last completed thermal Dot2 / double residual | 4.1361725750449512e-13 / 8.1102067117486865e-13 |
| Completed coarse-LU record / mechanics diagnostic / displacement file | None / none / none |

The available-memory stop occurred before a completed coarse setup record.
The process peak is not an LU-memory measurement. Coarse dimension, factor
nonzeros, LU memory and factor time remain unproven at 64×48. No further
numerical run followed the stop. The retained ruling is not a waiver; this
MUST remains open pending completed measurements within the existing gates
or an explicit M3-LS/architect disposition.

Use the additional-resolution command below with `PRODUCT_COARSE_METRICS`
and `--out` under `$EVIDENCE_DIR/must-scope-real-plane-64x48/` and monitor log
`$LOG_DIR/must-scope-real-plane-64x48.log` (same card prefix). The trial's
`preflight.json`, `provenance.json` and `verification.json` preserve start
observations, hashes and missing completion records; the log's
`.resources.json` preserves the stop.

The Release target build passed. The same explicit two-test CTest selection
passed 2/2, 0 failures, in 14.59 s (thermoelastic 1.96 s, CLI 12.59 s).
An initial invocation failed in the dynamic loader because the runtime
library path omitted PETSc and parallel HDF5; after restoring the configured
PETSc, HDF5, hypre and dependency library directories in `LD_LIBRARY_PATH`,
both unchanged tests passed. No full suite or other CTest selection was run.
Pinned clang-format 23.1.5 `--dry-run --Werror` passed on the existing product
implementation and C++ acceptance file. External log basenames (same card
prefix): `must-scope-build.log`, `must-scope-related.log` / `.xml` (loader
failure), `must-scope-related-env.log` / `.xml` (passing run) and
`must-scope-format.log`.

#### Residual-review follow-up on `03b45751`

One unchanged 64×48, levels=0, np1 trial followed the final related tests.
The input, observer and resource-monitor hashes match the preceding trial.
The production source is byte-identical to the reviewed HEAD; the freshly
rebuilt Release executable has its own recorded hash. Only external output,
log and MPI temporary destinations changed. The original gates were retained.

| Observation | Value |
| --- | --- |
| Invocation preflight 1-minute load / MemAvailable | 5.53076171875 / 6522656 KiB = 6369.78125 MiB |
| Stop condition | Box MemAvailable 4179588 KiB = 4081.62890625 MiB, below 4 GiB |
| Largest observed process VmHWM | 1914876 KiB = 1869.99609375 MiB |
| Monitored runtime before termination | 53.69014604401309 s |
| Child exit / monitor exit | SIGTERM (-15) / 99 (resource stop) |
| Thermal Dot2 / double residual; iterations | 4.1361725750449512e-13 / 8.1102067117486865e-13; 92 |
| Completed coarse-LU record / mechanics diagnostic / displacement file | None / none / none |

No numerical run followed this stop. The process peak is not an LU-memory
measurement. The required coarse dimension, factor nonzeros, memory and time
remain unproven; no explicit M3-LS/architect waiver was found. The CodeBuddy
advisory MUST is verified and remains open, as does the matching OAI MUST.

Use the additional-resolution command below with `PRODUCT_COARSE_METRICS`
and `--out` under `$EVIDENCE_DIR/residual-audit-real-plane-64x48/` and monitor
log `$LOG_DIR/residual-audit-real-plane-64x48.log` (same card prefix).
The trial's `provenance.json` and `verification.json`, and the monitor's
`.log.resources.json`, preserve the command, hashes, gates and missing records.

#### CodeBuddy-MUST follow-up on `a83a217e`

One unchanged 64×48, levels=0, np1 trial followed the two related tests.
The input, coarse observer, resource monitor and production-source hashes
match the preceding trial. Shared CPU stress delayed both preflights; the
original load, available-memory and per-process RSS gates were retained.

| Observation | Value |
| --- | --- |
| Invocation preflight 1-minute load / MemAvailable | 5.5029296875 / 6662952 KiB = 6506.7890625 MiB |
| Stop condition | Box MemAvailable 4186824 KiB = 4088.6953125 MiB, below 4 GiB |
| Largest observed process VmHWM | 2574.37109375 MiB |
| Monitored runtime before termination | 61.52612751800916 s |
| Child exit / monitor exit | SIGTERM (-15) / 99 (resource stop) |
| Thermal Dot2 / double residual; iterations | 4.1361725750449512e-13 / 8.1102067117486865e-13; 92 |
| Completed coarse-LU record / mechanics diagnostic / displacement file | None / none / none |

No numerical run followed this stop. The whole-process peak does not measure
LU memory. Coarse dimension, factor nonzeros, factor memory and factor time
remain unproven; the CodeBuddy MUST is valid and remains open.
M3-LS ruling U-20261212-094 clears four code-review false positives but
explicitly retains coarse-LU memory/time acceptance. It is not a waiver of
this measurement, and no specific waiver was found in the PR discussion.

The Release target build passed. The same explicit two-test CTest selection
passed 2/2, zero failures, in 59.74 s (thermoelastic 17.06 s, CLI 42.14 s).
Pinned clang-format 23.1.5 is clean. The only C++ change is the advisory's
one-line comment documenting that the observer's PETSc vector aliases the
storage consumed by the subsequent MFEM residual and R5 gate.

Use the additional-resolution command below with `PRODUCT_COARSE_METRICS`
and `--out` under `$EVIDENCE_DIR/cb-coarse-real-plane-64x48/` and monitor log
`$LOG_DIR/cb-coarse-real-plane-64x48.log` (same card prefix). The trial's
`provenance.json` and `verification.json` and the log's `.resources.json`
preserve the measurements. External logs (same prefix) are `cb-coarse-build.log`,
`cb-coarse-related.log` / `.xml` and `cb-coarse-console.log`; the latter
and `cb-coarse-test-wait.log` preserve preflight waits. The external
`cb-coarse/` directory preserves the ruling and PR-discussion snapshots.

#### Ruling-delivery follow-up on `11be2f6c`

After the 17:19 ruling was delivered, one unchanged 64×48, levels=0, np1
trial used the same input, observer, resource monitor and production source;
their hashes match the preceding CodeBuddy follow-up. Only external output,
log and MPI temporary destinations changed. All resource gates were retained.

| Observation | Value |
| --- | --- |
| Invocation preflight 1-minute load / MemAvailable | 3.396484375 / 6172664 KiB = 6027.9921875 MiB |
| Stop condition | Box MemAvailable 4139544 KiB = 4042.5234375 MiB, below 4 GiB |
| Largest observed process VmHWM | 2504.81640625 MiB |
| Monitored runtime before termination | 63.2473214599886 s |
| Child exit / monitor exit | SIGTERM (-15) / 99 (resource stop) |
| Thermal Dot2 / double residual; iterations | 4.1361725750449512e-13 / 8.1102067117486865e-13; 92 |
| Completed coarse-LU record / mechanics diagnostic / displacement file | None / none / none |

No numerical run followed this stop. The process peak does not measure LU
memory. Coarse dimension, factor nonzeros, factor memory and factor time
remain unproven; the CodeBuddy MUST remains open. No code, test or threshold
change can substitute for this missing measurement or its explicit disposition.

The Release build command shown below passed. The explicit related selection
`ctest --test-dir "$BUILD" -j1 --output-on-failure -R '^(solve_product_cli|solve_product_thermoelastic)$'`
passed 2/2, zero failures, in 15.02 s (thermoelastic 2.21 s, CLI 12.66 s),
before the resource stop. No full CTest suite was run. Pinned clang-format
23.1.5 `--dry-run --Werror` passed on the unchanged product source and C++ test.

Use the additional-resolution command below with `PRODUCT_COARSE_METRICS`
and `--out` under `$EVIDENCE_DIR/ruling-delivery-real-plane-64x48/` and monitor
log `$LOG_DIR/ruling-delivery-real-plane-64x48.log` (same card prefix).
The trial's `provenance.json` and `verification.json` and the log's
`.resources.json` preserve the start observations, hashes and missing records.
External logs (same prefix) are `ruling-delivery-build.log`,
`ruling-delivery-related.log` / `.xml`, `ruling-delivery-test-preflight.log`
and `ruling-delivery-coarse-console.log`.

Existing component refinement evidence from the successful baseline ar-scan
(the component files are unchanged):

| Case | DOFs | Iterations | True relative residual | Peak RSS MiB |
| --- | --- | --- | --- | --- |
| A-ar33-e1 | 39975 | 14 | 9.748831399030118e-13 | 272.8828125 |
| H-ar33-40x24 | 154791 | 15 | 4.4687840115946245e-13 | 981.83984375 |
| L-20x12 | 107625 | 19 | 6.569715296463585e-13 | 981.83984375 |
| L-40x24 | 416745 | 21 | 2.655606292339108e-13 | 2683.53515625 |

H/A iteration ratio is 15/14 = 1.0714285714; L refinement ratio is
21/19 = 1.1052631579. Existing component assertions passed without changes.
The larger baseline wire_stack also passed, in 346.57 s, with observed
VmHWM 3676848 KiB (3590.671875 MiB), below this card's 4096 MiB ceiling.

The fresh 16-test regression passes the same unchanged ar-scan assertions:
14 / 15 / 19 / 21 iterations and the same four residuals shown above.
Observed peak RSS for those records is respectively 273.10546875,
982.125, 982.125 and 2682.8515625 MiB. ar_scan took 90.5373 s;
wire_stack took 473.782 s and passed. The regression monitor's largest
observed process VmHWM was 3681784 KiB (3595.4921875 MiB), below 4096 MiB;
it reported no resource stop. Both changed acceptance entries are included
(thermoelastic 2.0801 s, CLI 12.5099 s), as are all other 14 required entries.
The complete CTest log and JUnit report record 16/16 passed, 0 failures,
667.92 s. No full repository CTest suite was run.

Baseline uncut np1 displacement `VTKHDF/hex/PointData/U` SHA256:

| PC | Baseline hash | Branch hash |
| --- | --- | --- |
| gamg | 677bea0b0f02d151c4a32ea19584d05a79d193033aac8950341b47ac667f2512 | 677bea0b0f02d151c4a32ea19584d05a79d193033aac8950341b47ac667f2512 |
| boomeramg | 20ffad0220e42d29b7f55b4d5c0649a852392379927b592e531490912c01da9c | 20ffad0220e42d29b7f55b4d5c0649a852392379927b592e531490912c01da9c |

Both baseline and branch were rerun with the identical uncut analytic case,
np1 and environment during the resume. Every `PointData/U` dataset hash is
identical, including the three empty blocks (SHA256
`e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855`).
The new baseline hashes also match the original baseline record.

Additional evidence commands (external tooling and generated artifacts only):

```sh
set -eu
export OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1
"$PYTHON" "$EVIDENCE_DIR/compare_pcs.py" "$PWD" "$BASELINE_SOLVER" \
  "$EVIDENCE_DIR/resume-main-digests"
"$PYTHON" "$EVIDENCE_DIR/compare_pcs.py" "$PWD" \
  "$BUILD/apps/chipcae-solve/chipcae-solve" "$EVIDENCE_DIR/resume-branch-digests"

export CHIPCAE_IMPORT_EXE="$BUILD/kernel/chipcae-import"
export CHIPCAE_PREVIEW_EXE="$BUILD/preview/chipcae-preview"
export CHIPCAE_SOLVE_EXE="$BUILD/apps/chipcae-solve/chipcae-solve"
export CARDA_MECH=fem_vem.solid PETSC_OPTIONS='-info :ksp'
export CARDA_LINEAR='{"preconditioner":"pmg_colagg"}'
export LD_PRELOAD="$EVIDENCE_DIR/capture/build-mpi5/libproduct_matrix_capture.so"
for N in 4 8 16; do
  if [ "$N" = 4 ]; then export CHIPCAE_MPIEXEC="$MPIEXEC"; else unset CHIPCAE_MPIEXEC; fi
  export CARDA_MESH="{\"nx\":$N,\"ny\":$N,\"levels\":0,\"max_ratio\":100,\"min_elems_per_layer\":1}"
  export PRODUCT_MATRIX_EVIDENCE="$EVIDENCE_DIR/resume-board$N-matrices"
  mkdir -p "$PRODUCT_MATRIX_EVIDENCE"
  "$PYTHON" "$EVIDENCE_DIR/run_monitored.py" "$LOG_DIR/resume-board$N.log" \
    "$PYTHON" "$CARDA_HARNESS" warpage "pmg-product-resume-$N"
  "$PYTHON" "$EVIDENCE_DIR/check_matrix.py" "$PRODUCT_MATRIX_EVIDENCE"
done
unset CHIPCAE_MPIEXEC PRODUCT_MATRIX_EVIDENCE LD_PRELOAD
CARDA_LINEAR='{"preconditioner":"boomeramg"}' \
CARDA_MESH='{"nx":4,"ny":4,"levels":0,"max_ratio":100,"min_elems_per_layer":1}' \
"$PYTHON" "$EVIDENCE_DIR/run_monitored.py" "$LOG_DIR/resume-boomer4.log" \
  "$PYTHON" "$CARDA_HARNESS" warpage pmg-product-resume-boomer4
"$PYTHON" "$EVIDENCE_DIR/compare_board.py" "$CARDA_RUNS"
```

The additional resolution check uses the copied synthetic case described
above and the same resource monitor (run only after the regression finishes
and the start conditions hold):

```sh
PRODUCT_COARSE_METRICS="$EVIDENCE_DIR/real-plane-64x48/coarse.jsonl" \
LD_PRELOAD="$EVIDENCE_DIR/coarse-metrics/build/libproduct_coarse_metrics.so" \
"$PYTHON" "$EVIDENCE_DIR/run_monitored.py" \
  "$LOG_DIR/resume-real-plane-64x48.log" \
  "$BUILD/apps/chipcae-solve/chipcae-solve" \
  --case "$EVIDENCE_DIR/real-plane-64x48/inputs/case.json" \
  --profile "$EVIDENCE_DIR/real-plane-64x48/inputs/profile_r1.json" \
  --out "$EVIDENCE_DIR/real-plane-64x48/output"
```

`EVIDENCE_DIR` denotes the external `*-evidence/` directory, `LOG_DIR` the
external task logs, and `CARDA_RUNS` the supplied harness's `runs/` directory.
For the actual 16 run, the external coarse-setup observer was additionally
preloaded and `PRODUCT_COARSE_METRICS` named its JSONL output. The monitor
checks the start load/available-memory conditions and samples child-process
RSS and box available memory every 0.1 s; it does not alter any solver inputs.

The observer is built separately with plain cmake, Release, PETSc pkg-config,
the matching MPI wrapper and `OMPI_CXX` set to the system C++ compiler. It is
not a repository dependency, product change, solver replacement or refinement.

External task-log basenames (prefix `solve-ls-femvem-pmg-colagg-product-`):
`configure.log`, `baseline-build.log`, `preview-build.log`, `baseline-tests.log`,
`baseline.xml`, `red-build.log`, `red-tests.log`, `impl-build.log`,
`unit-tests.log`, `unit.xml`, `main-digests.log`, `board4.log`,
`board4-independent.log`, `wire-stack-rss.log` and the resource-gate logs.
The card-A run directory `runs/pmg-product-4` contains `summary.json`, decoded
VEM_LINEAR observations and all subprocess logs. External `*-evidence/`
contains baseline ar-scan JSON records, baseline field digests, the preserved
main solver, the matrix observer/checker and generated binary matrices.
No generated case or field data is committed.

Resume log basenames (same card prefix): `resume-build.log`,
`resume-regression.log`, `resume-regression.xml`, `resume-main-digests.log`,
`resume-branch-digests.log`, `resume-board{4,8,16}.log`,
`resume-board{4,8,16}-independent.log`, `resume-mesh-sequence.json`,
`resume-boomer4.log`, `resume-comparison.json` and
`resume-coarse-observer-build.log`, plus `resume-real-plane-64x48.log`.
Monitored commands also have
`.log.resources.json` reports. Fresh harness outputs are in
`runs/pmg-product-resume-{4,8,16,boomer4}`; original outputs are preserved.

## Scope and test changes

- The old C++ assertion rejected every `pmg_colagg` request. Its replacement
  checks explicit component rejection for the existing overconstrained fixture;
  added pure Hex27 coverage requires actual two-level PCMG, successful explicit
  dispatch, analytic displacement and two independent residual checks. A thin
  prism checks the component's insufficient-support reason.
- The old CLI `colagg` case required a nonzero exit. Its replacement requires
  success on the existing uncut coupled fixture and verifies displacement and
  requested/used PC. Each existing cut fixture is additionally run with
  `pmg_colagg`; failure must explain its cause, publish no displacement, and
  contain no fallback PC observation.
- Existing gamg/boomeramg, missing/direct PC and other assertions, thresholds and
  timeouts are unchanged. No CMake registration is added.

The first implementation pass found clean baseline `d35818f3`, with the old
rejection and tests, rather than the implementation/test commits described by
that pass's resume prompt. Tests were revised before implementation and retained
together in `76d927f5`, without a separate failing-test commit. The present
resume starts from that existing implementation and retains all assertions and
history; its repository changes only extend this evidence README.

## Review scope disposition on `1f0bf1d4`

The machine-local helper path in the follow-up CTest command is replaced by
its explicit two-test selection. No internal absolute path remains in this
README. The evidence file is retained because it is explicitly allowed by
the brief's file scope and required by acceptance item 7.

At that revision, the following two review requests conflicted with the brief:

| Review item | Current brief constraint |
| --- | --- |
| Observe the actual component PC before reporting `pc_used` | Dispatch contract item 1 explicitly requires direct assignment of `pmg_colagg`, without `PCGetType`, and states that the shared comparison is naturally false on this path. |
| Propagate caller stopping settings or reject unsupported settings | The brief explicitly requires component-owned 1e-12 / 1000 stopping constants, forbids changing the component, and excludes reading case `solver.linear.rtol` / `max_iter`. |

The public `Problem` has no tolerance or iteration-limit fields. `kRtol`
(1e-11) and `kMaxIterations` (1000) are internal constants for the legacy PC
branch. The component sets its own tolerances during setup and on every CG
restart, so adding a `KSPSetTolerances` call before the component would be
ineffective. U-20261212-108 now authorizes the live-PC observation described
above. The caller-stopping-settings policy remains outside this card; no
public interface, component, solver threshold or stopping policy is changed.

## Residual-source review verification on `03b45751`

The residual-source MUST is not reproduced on the reviewed HEAD. The
component value populates the diagnostic `ksp_residual` only. After the PETSc
block, the product multiplies the returned solution by the reduced MFEM
matrix, forms `A*x-b` on free DOFs, and assigns its norm to
`Result.residual_norm` before the unchanged multiplicative R5 gate. The PETSc
solution aliases that same solution storage. The independently recomputed
PETSc `true_residual` is another diagnostic; neither diagnostic is assigned
to the public result. No production change is needed for this finding.

The existing colagg test now distinguishes these sources by scaling the
solution after component convergence through the internal test observer.
Scaling by `1+1e-9` must produce a product relative residual within `1e-12`
of `1e-9`; scaling by `1+1e-6` must fail the existing `1e-7` product guard.
The original unperturbed analytic and independent `1e-12` acceptance checks
remain unchanged. These injected cases test reporting and the internal
guard, and do not establish acceptance of a perturbed solution at `1e-12`.

Both related tests passed against the reviewed production source (2/2,
14.67 s). A temporary mutation that instead reports the component residual
failed the new reporting assertion in `solve_product_thermoelastic` (CTest
exit 8). The mutation was restored byte-for-byte and is not committed.
External log basenames use the same card prefix: `residual-audit-build.log`,
`residual-audit-related.log` / `.xml`, `residual-mutant-build.log`, and
`residual-mutant.log` / `.xml`. The unchanged production source is preserved
in the external evidence directory's `residual-audit/` subdirectory.

After restoring the source, the Release build of the product test, CLI test
and solver succeeded. The final related selection passed 2/2, 0 failures,
in 14.85 s (thermoelastic 2.21 s, CLI 12.62 s):

```sh
cmake --build "$BUILD" --parallel 2 --target \
  chipcae_test_product_thermoelastic chipcae_test_product_cli chipcae-solve
ctest --test-dir "$BUILD" -j1 --output-on-failure \
  -R '^(solve_product_cli|solve_product_thermoelastic)$'
```

Only these related tests were run; the mutation check selected
`^solve_product_thermoelastic$`. No full CTest suite was run. Pinned
clang-format 23.1.5 was clean. Final logs (same card prefix) are
`residual-final-build.log` and `residual-final-related.log` / `.xml`;
`residual-final-preflight.log` records the start-condition waits.

## Unverified scope

The approved Mac run above closes the 64×48 coarse-LU memory/time check on
macOS arm64. Earlier box resource stops remain historical evidence. Full
customer-board E2E acceptance and the card-A driver adaptation remain outside
this card; the completed measurement uses synthetic inputs. Cut-column support
is measured only on the synthetic cases above and is not expanded by this
change. This documentation round runs no Mac command and adds no case data.
