# N14 outline residual audit

**Collection is incomplete and acceptance is red.** The authorized resumption
on 2026-12-18 initially passed the host limits (one-minute load 5.63,
MemAvailable 8,064,428 KiB). Before dispatch, a new inspection measured load
6.60, exceeding the unchanged limit of 6; MemAvailable was 7,153,912 KiB,
above its 4,194,304 KiB minimum. The current DIAG-ACK requires stopping further
dispatch on that new breach. No build, driver or diagnostic was dispatched in
this resumption, and locked main remains unmeasured. These new observations
are recorded separately in `resumption_attempts`; the earlier three-target
results and resource breaches are preserved. `verify` rejects the incomplete
evidence. No complete acceptance is claimed.

`reproduce.py` exports immutable source archives, builds independent references
and targets serially, executes the original FVM baseline driver, and replays only
its saved outline input for diagnostics. Numerical failures and exact-comparison
failures remain failures in the evidence. Collection success does not turn an
original gate green or count as either complete CTest entry passing.

The permitted change is this report, the collector/verifier and `evidence.json`.
Product sources, fixtures, assertions, expected values, CMake and CI are unchanged.
The acceptance Python block below is preserved from the test-first commit.

## Reproduction

Run from the repository root, keeping the inherited PATH and BASH_ENV. Build
commands use plain `cmake` inside Bash so the existing queue functions remain in
effect. Never source an older toolchain environment script. All archives, builds,
debugger programs, complete logs and binary results go into the output directory.

```bash
set -eu
d=solvers/fvm/elastic/docs/n14_outline_residual_audit
out=$(mktemp -d)
tip=b079ce13b2260ced653a47e01f996f6150592297
export OMP_NUM_THREADS=2 OPENBLAS_NUM_THREADS=1 OMP_PROC_BIND=false
# Set GDB to an available external debugger executable if it is not on PATH.
awk 'NR==1 {exit !($1<=6)}' /proc/loadavg
awk '/^MemAvailable:/ {ok=($2>=4194304)} END {exit !ok}' /proc/meminfo
python3 -B "$d/reproduce.py" collect --tip "$tip" --out "$out"
python3 -B "$d/reproduce.py" verify --input "$out/evidence.json"
python3 -B "$d/reproduce.py" verify --input "$d/evidence.json"
git diff --check
```

The locked SHA remains the target even when the remote-tracking branch advances.
At resumption, origin/main resolved to 4e17f5bb8aff18f06287ecdc02da28d50bae8605;
this does not change the locked target or supply its missing measurements.

The output directory must be outside the repository and must not already contain
an evidence file. `evidence.local.json` and `local-environment.json` retain local
paths for inspecting raw artifacts; keep both private. Public evidence substitutes
logical artifact and dependency identifiers and retains SHA-256 digests.

Discovery honors MFEM_DIR, HDF5_ROOT and CMAKE_PREFIX_PATH and otherwise examines
installed CMake/package metadata in the surrounding dependency store. A missing
required dependency produces incomplete evidence and a nonzero exit. The exact
configuration is:

```bash
cmake -S "$src" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCHIPCAE_BUILD_TESTS=OFF -DCHIPCAE_ENABLE_MPI=ON \
  -DCHIPCAE_ENABLE_HDF5=ON -DCHIPCAE_ENABLE_MFEM=ON \
  -DCHIPCAE_ENABLE_JSONCONS=ON
cmake --build "$build" --target chipcae-solve -j2
```

The unmodified original command runs before diagnostics for every target:

```bash
python3 -B "$src/tests/solve/test_region_piece_union.py" "$exe" "$mpi" "$src" \
  --fvm-baselines-only --baseline-output "$run/baselines.json" \
  --main-executable "$ref" --comparison-base "$base"
```

CHIPCAE_REGION_UNION_MAIN_EXECUTABLE, CHIPCAE_REGION_UNION_CONVEX_REFERENCE and
CHIPCAE_REGION_UNION_COMPARISON_BASE select an explicit reference using the
original driver's interface. Specified invalid references fail without fallback.
Executable references require a distinct build with a CMake cache pointing to a
source checkout at the full declared base; the executable must run `--help`.
Snapshots must declare the same full base and contain both mandatory FVM cases.
When both are specified, the executable is used, while the snapshot base is still
validated. Without either, PR_BASE_SHA/PUSH_BEFORE_SHA follow the workflow event
rule; absent a nonzero event base, each target's first parent is independently
archived and built. These references are **box first-parent replays**. They do
not establish which executable or snapshot the historical Mac job used.

The collector rejects inherited PETSC_OPTIONS and PYTHONOPTIMIZE. Existing
CHIPCAE_REGION_UNION_RUN_TIMEOUT variables are preserved. The original driver's
per-solver timeout is unchanged; the diagnostic replay uses its outline timeout.
Resource checks precede configure, build and driver/replay dispatch. Process-tree
RSS, host load and available memory are sampled during each command. A breach
prevents further dispatch; queued builds are never killed. Sampling is discrete,
not a proof of every instantaneous peak between samples.

## Measurement and verification

Diagnostics use only `-info -fvm_elastic_ksp_monitor_true_residual
-fvm_elastic_ksp_converged_reason -fvm_elastic_ksp_view`. GDB observes existing
VecCopy, MatNullSpaceRemove, KSPSolve, KSPMonitor and nested PCApply boundaries.
It reads memory without inferior function calls, injected libraries, variable
assignments or source edits. Auxiliary debug types are compiled outside the repo
from installed PETSc headers and the archived coarse-structure field declarations;
they are loaded into GDB, never linked into the solver. This observer supports
the measured Linux x86-64, real-double, 32-bit-PetscInt, CPU/rank-one ABI. Other
storage layouts or missing observations cause incomplete collection.

The pre-projection RHS copy is checked against the RHS at the first projection.
The projected RHS, CSR matrix, rigid modes, each KSPSolve's initial solution,
actual iteration solutions, and the solution after rigid removal are copied out.
PC entries and returns are paired by identity and nesting; shell and inner Jacobi
records stay separate. Offline NumPy/SciPy calculations provide physical and
projected-RHS residuals, vector norms, PC inner products and correction residuals.
Neither symmetry nor isolated positive PC products establishes positive
definiteness. Zero-denominator ratios retain their norms and have a null ratio.

Each solve round records the actual absolute tolerance, remaining budget, reason,
local and cumulative iterations. The verifier recomputes thresholds with 4 epsilon
at entry and 8 epsilon after rigid removal, checks the 500-iteration/six-round
limits, and forbids continuation after a terminal failure or a passing round.
Threshold checks use relative tolerance 5e-12 and absolute tolerance 1e-25;
independent residual alignment uses relative 5e-6 and absolute 1e-18. These
recomputation tolerances never enter the original exact comparison.

The normalized coarse-operator SVD uses a declared relative cutoff of 1e-13.
Its rank is an independent observation, distinct from the product's retained
column count and logged Ritz spectral gap. The parent has no COARSE diagnostics;
its absent product spectral log is retained as absent, rather than reconstructed
as an emitted diagnostic. Full raw arrays remain external; public evidence keeps
full-precision scalar trajectories, hashes, excerpts and original exit codes.
Successful original manifests do not expose KSP iterations or reasons. Those
counters are explicitly unavailable for the original successful process;
monitored/debugger counters are compared to each other, and their exported output
bits are separately checked against the original result with exact_convex.

## Locked revisions and environment

Both required ancestor checks passed: #495 is an ancestor of e3034da1, which is
an ancestor of locked main. The target fixture hashes are identical. #495's
elastic implementation is byte-identical to locked main. Later changes in
fvm_pipeline.cpp/main.cpp affect CLI failure reporting and are listed separately
in `upstream.later_cli_diff`; they must not be counted as numerical changes.

| Target role | Full target SHA | Default independently built reference |
| --- | --- | --- |
| #495 parent | 3feb77766c259d8066040560ff9c14668262d697 | 2985071ace6abbc96e6e05acb642d40bf5ec0971 |
| #495 | a70dd6fdf1021d86828d85f33d2589d23cf7913a | 3feb77766c259d8066040560ff9c14668262d697 |
| Historical log revision | e3034da1d5efda193f5a9a4afe787e916b07e6f1 | 3e7ae84e8dae5c0d989d716cf3e2fe96bdd5fdf4 |
| Locked main | b079ce13b2260ced653a47e01f996f6150592297 | 11461b1fcf3c9bf74ef4735aa35e96b76b45bb72 |

| Component | Observed box inventory |
| --- | --- |
| Platform/compiler | Linux x86-64; Debian GCC 14.2.0 |
| Target build | Release; -O3 -DNDEBUG; C++20; no added floating-point flags |
| MFEM/PETSc | PETSc-enabled MFEM 4.10.0; PETSc 3.24.3 |
| MPI | Open MPI 5.0.11; linked libraries and CMake compiler selection recorded |
| jsoncons | 1.4.0; installed version metadata hashed |
| Solver HDF5 | 1.14.6; enabled and linked |
| BLAS | One solver BLAS implementation: OpenBLAS 0.3.34, OpenMP build |
| Python readers | Python 3.13.5; h5py 3.16.0; NumPy 2.5.5; SciPy 1.18.1 |
| Debugger | GDB 16.3, extracted into external scratch storage |
| Profile/threads | CPU, one rank, zero GPUs; OMP=2, OpenBLAS=1, binding=false |

The evidence retains package/config hashes, linked library names, compiler
commands, wrapper resolution, executable hashes and both raw-file and canonical
input hashes. Different executable hashes are not required: independent archive,
configuration and build provenance establishes separate references. jsoncons's
installed version metadata is hashed with the dependency inventory.

The box originally had neither GDB nor LLDB. Debian debugger packages and their
runtime libraries were extracted outside the repository. Their wrapper resets
the debugger-specific library/Python environment for the inferior; no solver
dependency or PATH was changed. This is a recorded deviation from the initial
availability risk, not a solver build configuration change.

## Collected results and earliest observed differences

The committed [evidence.json](evidence.json) contains three completed targets,
26 command/result records, seven completed independent Release builds and the
archive record for the undispatched final target. All seven configure/build pairs
returned zero. The fourth reference was built but the resource breach prevented
the locked-main target from being dispatched. First/reference rows describe the
same single comparison; they are not two independent successful gates.

| Target | Driver exit | Outline first solver exit | Repeat vs first | Third vs first | First vs reference | No-region first vs reference |
| --- | ---: | ---: | --- | --- | --- | --- |
| 3feb7776 | 0 | 0 | pass | pass | pass | pass |
| a70dd6fd (#495) | 1 | 0 | pass | pass | **fail: warpage bits** | **fail: warpage bits** |
| e3034da1 | 0 | 0 | pass | pass | pass | pass |
| b079ce13 | not dispatched | not reached | not reached | not reached | not reached | not reached |

All reached original solves, read-backs and exact-comparison transitions are
recorded separately. #495's original failures are:

```text
FAIL no-region FVM bitwise baseline: ('convex summary differs bitwise', 'warpage_pv', '3efadfd6a65a4a58', '3efadfd6a65a53a0')
FAIL outline-only FVM bitwise baseline: ('convex summary differs bitwise', 'warpage_pv', '3ef2bc9f97e7c78c', '3ef2bc9f97e7b36e')
```

These are reached, failing original assertions, with successful solver exits;
they are distinct from numerical nonconvergence. Inputs, family, mechanics and
T_max are tested before the failing warpage assertion. Later mesh/cell assertions
in that failing invocation must not be claimed as passed. Repeat/third checks
pass against each target's own first run.

| Outline diagnostic | Rounds | Iterations | Reason | Physical residual | Physical threshold | Coarse columns / independent SVD rank | PC call pairs |
| --- | ---: | ---: | ---: | ---: | ---: | --- | ---: |
| 3feb7776 | 1 | 116 | 3 | 1.370936361471739e-10 | 1.0979040923598935e-9 | 60 / 39 | 232 |
| a70dd6fd | 1 | 113 | 3 | 8.332077953661132e-10 | 1.0979040923598935e-9 | 39 / 39 | 226 |
| e3034da1 | 1 | 113 | 3 | 8.332077953661132e-10 | 1.0979040923598935e-9 | 39 / 39 | 226 |

The monitor and debugger agree on exits, round/iteration counts and full-precision
exit records for these three targets. Offline physical residuals/thresholds agree
within the declared recomputation tolerances. Their monitored and debugger output
bits pass the unchanged exact assertions against the unmonitored first result.
Every recorded round starts with budget 500; no continuation round was invented.
There are 117/114/114 actual iteration solutions and 232/226/226 paired PC calls.

All three observed matrices are 576 by 576 with 201,590 stored nonzeros. Matrix
and physical-load hashes are identical across these three revisions. The first
observed initial-solution hash changes at #495, before KSPSolve, and is identical
between #495 and e3034da1. Thus the earliest measured numerical-state difference
in the adjacent pair is already present in the coarse initial solution; it is
not a claim to have traced every preceding arithmetic operation. #495 logs
raw=60, retained=39, discarded=21 and product spectral gap 1430508034.7191625.
The parent has no corresponding emitted COARSE spectral log.

The common matrix has infinity norm 3046255658.865568, diagonal range
[75388345.56031784, 1133795789.6053936], Frobenius norm 14904661050.521442,
and symmetry defect 1.0219847791344653e-6. Six rigid modes and independent
left/right defects, load compatibility, PC metrics and residual trajectories
are retained with their original norms. They do not establish definiteness.

The largest sampled command-tree RSS was 2,142,052 KiB, within its 4,194,304 KiB
cap. Global host load and available memory breached their separate limits during
`r3.reference.build`; its preflight had passed (load 4.09521484375 and available
memory 8,847,688 KiB). Monitoring covers the child command trees at roughly
quarter-second intervals; no instantaneous-peak guarantee is made.

## Validation status and deviations

The 2026-12-18 resumption stopped on its own newly measured resource breach,
not on the earlier blocked disposition. Only read-only inspection and evidence
updates preceded that stop. No fresh collection or prerequisite-dependent mutation
run was dispatched afterward. Direct verification and the committed-evidence
acceptance test remain red because locked-main collection is still missing.
The CLI and original acceptance assertions are unchanged.

The previous unchanged executable acceptance block ran 11 tests and reported 11 failures,
zero skips/errors, after 1347.798 seconds. Real collection returned 1 for the
resource blockage. Negative mutations did not reach their mutation bodies,
because they correctly require successful collection and acceptance of the
unmodified evidence first. No successful mutation-rejection coverage or complete
four-target validation is claimed. Generated-copy and committed `verify` commands
both return 1 with an incomplete-evidence diagnostic.

The initial implementation probes exposed a debugger-helper compiler-wrapper
mismatch, optimized private-frame visibility, a GDB template pointer-stride issue
and dependency-prefix sanitization. Those collector issues were corrected within
the allowed file. One earlier acceptance attempt was stopped at an idle Python
boundary after its active build finished; no build/queue descendant was signaled.
That earlier final attempt stopped itself under the required resource guard. The original
acceptance block and every assertion remain byte-identical to the test-first
commit. No CTest registration or full/high-memory CTest group was added or run.

The four-target run, full positive verify and mutation acceptance remain blocked.
Continuing this collection after the host breach, changing the resource limits,
or controlling other shared jobs is outside this audit's authorized dispatch.
Preserve these results for M3-LS/chief disposition and a suitable future resource
window. The locked-main row remains unmeasured even though its elastic source
hash matches #495.

## Historical comparison, hypotheses and stopping conditions

The supplied brief summarizes Mac run 49752809746, job 153268112725, at
e3034da1: both shared outline cases failed their first solve with exit 1,
reason -3, cumulative 500 iterations and physical residual 5.46276e-9. Their
outline exact comparison was not reached. This is a supplied historical summary,
not a newly downloaded full log. Its round count, physical RHS, matrix, iterates,
PC pairs, actual attainable threshold and reference provenance remain unknown.

The same revision's box solve reaches a successful physical gate and later exact
comparisons. The earliest supported Mac/box difference is therefore the first
outline solver's termination, before the exact gate. It is not evidence that the
Mac baseline/reference comparison failed. The box's #495/parent comparison,
separately, reaches and fails the frozen warpage bit gate with successful solves.
Only that adjacent parent/#495 pair isolates the change; e3034da1 and locked main
provide historical/current context and are not additional single-change proofs.

| Hypothesis | Supporting or limiting observation |
| --- | --- |
| #495 cannot affect explicit Jacobi | Refuted by the source path and observed Ritz shell around inner Jacobi; the adjacent pair also changes warpage bits. This does not attribute the Mac failure. |
| Reference drift caused the logged first numerical failure | The driver has not executed its reference comparison at that failure point. The later reference gate cannot explain that first solve's reason -3. The historical reference is nevertheless unverified. |
| Rigid/load incompatibility | Box left/right defects and load projections are measured independently. The Mac reached KSPSolve, so the earlier source checks did not throw; that is a control-flow inference, not a Mac vector measurement. |
| Matrix symmetry proves a valid positive-definite PC | Unsupported. Symmetry defects, rigid modes and individual PC products are retained; none proves positive definiteness on the deformation complement. Mac PC pairs are unavailable. |
| Physical gate or restart budget changed | Box round thresholds and budgets are checked against the unchanged 4/8-epsilon formulas, six rounds and shared 500 iterations. No invented continuation is added after a nonpositive reason. Mac intermediate rounds and actual thresholds are unavailable. |
| Platform/toolchain-dependent numerical behavior | The same elastic source succeeds on this box at e3034da1, while the supplied Mac summary reports exhaustion. This supports a platform/environment difference report; the missing Mac compiler, floating-point flags, PETSc/MPI/BLAS versions and state prevent assigning a root cause. |

Further attribution needs the exact historical Mac executable/reference base,
compiler and linker commands, dependency versions, original inputs/hashes and
boundary observations of the physical/projected RHS, operator, rigid modes,
iteration solutions and paired PC vectors. The Mac's first solve must be captured
before discussing any later reference gate. A source hash or positive inner
products on this box cannot substitute for those measurements.

No Mac job was launched, no FVM development or method comparison was reopened,
and no repair of the historical Mac failure is claimed. Changes to product code,
original tests, expectations, solver settings or Mac-only execution require
M3-LS/chief disposition under the brief's stopping rule. Missing historical
measurements remain explicit limitations of attribution.

## Automated acceptance

Run from the repository root. The runner and all generated artifacts stay outside
the repository. `CHIPCAE_AUDIT_TEST_TMP` optionally selects a scratch parent.
The locked main for this pass is `b079ce13b2260ced653a47e01f996f6150592297`.

```bash
export CHIPCAE_AUDIT_TEST_REPO="$PWD"
runner=$(mktemp "${TMPDIR:-/tmp}/n14-audit-acceptance.XXXXXX.py")
python3 -B - "$runner" <<'PY'
from pathlib import Path
import sys

readme = Path('solvers/fvm/elastic/docs/n14_outline_residual_audit/README.md')
source = readme.read_text().split('```python acceptance\n', 1)[1].split('\n```', 1)[0]
Path(sys.argv[1]).write_text(source + '\n')
PY
python3 -B "$runner" -v
```

The tests exercise the brief's real `collect` and `verify` command lines without
mocking builds, dependencies, the original driver or its results. Collection runs
once per test process and is shared by generated-evidence tests. No outer timeout
is added: queued builds and original solver timeouts retain their own behavior.
An absent collector fails before dispatch. A genuine gate failure may appear in
valid evidence; it must not be replaced with a passing comparison.

For mutation tests, the local evidence vocabulary is `rounds` (list), `round_id`,
`cumulative_iterations`, `round_start_threshold`, `physical_threshold`,
`input_hashes` (named SHA-256 strings), `reference.comparison_base` (full SHA),
`resources` (records), and stage fields `exact_convex_reached` (boolean) and
`comparison_outcome` (`pass` or `not_reached`, among other outcomes). Records may
be nested; these tests do not prescribe the rest of the evidence schema.
Each negative test first requires acceptance of the unmodified collected file,
then corrupts one requirement in a temporary copy. Rejection must be a normal nonzero
exit with a diagnostic, rather than a Python exception or an unknown subcommand.
Thus a verifier that rejects every file cannot satisfy the negative tests.

```python acceptance
import copy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


LOCKED_TIP = 'b079ce13b2260ced653a47e01f996f6150592297'
REPO = Path(os.environ.get('CHIPCAE_AUDIT_TEST_REPO', Path.cwd())).resolve()
AUDIT = REPO / 'solvers/fvm/elastic/docs/n14_outline_residual_audit'
TOOL = AUDIT / 'reproduce.py'


def fields(value, name):
    """Yield mutable owners of a named field without fixing record nesting."""
    if isinstance(value, dict):
        for key, child in value.items():
            if key == name:
                yield value
            yield from fields(child, name)
    elif isinstance(value, list):
        for child in value:
            yield from fields(child, name)


class OutlineResidualAuditAcceptance(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.scratch = tempfile.TemporaryDirectory(
            prefix='n14-audit-acceptance-', dir=os.environ.get('CHIPCAE_AUDIT_TEST_TMP'))
        cls.addClassCleanup(cls.scratch.cleanup)
        cls.root = Path(cls.scratch.name)
        cls.collected = None
        cls.collection_attempted = False
        cls.collection_result = None

    def invoke(self, *arguments):
        self.assertTrue(
            TOOL.is_file(),
            'missing audit CLI reproduce.py: collect/verify are not implemented')
        self.assertFalse(os.environ.get('PYTHONOPTIMIZE'),
                         'acceptance requires the original Python assertions enabled')
        command = [sys.executable, '-B', str(TOOL), *map(str, arguments)]
        result = subprocess.run(command, cwd=REPO, text=True, capture_output=True)
        detail = (f'command: {command!r}\nexit: {result.returncode}\n'
                  f'stdout:\n{result.stdout}\nstderr:\n{result.stderr}')
        return result, detail

    def verify_ok(self, path):
        result, detail = self.invoke('verify', '--input', path)
        self.assertEqual(result.returncode, 0, detail)

    def generated(self):
#Check the interface before any potentially costly dispatch.
        self.assertTrue(
            TOOL.is_file(),
            'missing audit CLI reproduce.py: collect/verify are not implemented')
        cls = type(self)
        if not cls.collection_attempted:
            cls.collection_attempted = True
            out = cls.root / 'collected'
            out.mkdir()
            cls.collection_result = self.invoke(
                'collect', '--tip', LOCKED_TIP, '--out', out)
            cls.collected = out / 'evidence.json'
        result, detail = cls.collection_result
        self.assertEqual(result.returncode, 0, detail)
        self.assertTrue(cls.collected.is_file(),
                        'collect succeeded without writing evidence.json')
        self.verify_ok(cls.collected)
        evidence = json.loads(cls.collected.read_text())
        self.assertIsInstance(evidence, dict)
        self.assertIn('schema_version', evidence)
        return evidence

    def owner(self, evidence, field, predicate=lambda value: True):
        matches = [record for record in fields(evidence, field)
                   if predicate(record[field])]
        self.assertTrue(matches, f'complete evidence lacks observable {field}')
        return matches[0]

    def round_list(self, evidence):
        return self.owner(evidence, 'rounds', lambda value:
                          isinstance(value, list) and bool(value))['rounds']

    def reject_mutation(self, mutate):
        evidence = copy.deepcopy(self.generated())
        before = json.dumps(evidence, sort_keys=True, allow_nan=False)
        mutate(evidence)
        after = json.dumps(evidence, sort_keys=True, allow_nan=False)
        self.assertNotEqual(before, after, 'negative test did not change evidence')
        path = self.root / (self.id().rsplit('.', 1)[-1] + '.json')
        path.write_text(after + '\n')
        result, detail = self.invoke('verify', '--input', path)
        self.assertGreater(result.returncode, 0, detail)
        diagnostic = result.stdout + result.stderr
        self.assertTrue(diagnostic.strip(), 'rejection must explain invalid evidence')
        for unexpected in ('Traceback (most recent call last)', 'unrecognized arguments',
                           "invalid choice: 'verify'", "can't open file"):
            self.assertNotIn(unexpected, diagnostic, detail)

    def test_01_collect_and_verify_generated_evidence(self):
        self.generated()

    def test_02_verify_committed_evidence(self):
        path = AUDIT / 'evidence.json'
        self.assertTrue(path.is_file(),
                        'missing committed evidence.json: no collected audit evidence')
        self.verify_ok(path)

    def test_03_verify_rejects_deleted_round(self):
        def mutate(evidence):
            self.round_list(evidence).pop()
        self.reject_mutation(mutate)

    def test_04_verify_rejects_not_reached_comparison_marked_pass(self):
        def mutate(evidence):
            candidates = [stage for stage in fields(evidence, 'exact_convex_reached')
                          if 'comparison_outcome' in stage]
            self.assertTrue(candidates, 'complete evidence lacks comparison stages')
            stage = next((stage for stage in candidates
                          if stage['exact_convex_reached'] is False), candidates[0])
#Also works on a box where all original comparisons were reached:
#declare this stage not reached while claiming its comparison passed.
            stage['exact_convex_reached'] = False
            stage['comparison_outcome'] = 'pass'
        self.reject_mutation(mutate)

    def test_05_verify_rejects_changed_input_hash(self):
        def mutate(evidence):
            hashes = self.owner(evidence, 'input_hashes', lambda value:
                                isinstance(value, dict) and bool(value))['input_hashes']
            key = next(iter(hashes))
            self.assertRegex(hashes[key], r'^[0-9a-f]{64}$')
            hashes[key] = ('1' if hashes[key][0] == '0' else '0') + hashes[key][1:]
        self.reject_mutation(mutate)

    def test_06_verify_rejects_invalid_reference_provenance(self):
        def mutate(evidence):
            reference = self.owner(evidence, 'reference', lambda value:
                                   isinstance(value, dict) and
                                   'comparison_base' in value)['reference']
            self.assertRegex(reference['comparison_base'], r'^[0-9a-f]{40}$')
            reference['comparison_base'] = '0' * 40
        self.reject_mutation(mutate)

    def test_07_verify_rejects_inconsistent_round_start_threshold(self):
        def mutate(evidence):
            record = self.owner(evidence, 'round_start_threshold', lambda value:
                                isinstance(value, (int, float)) and value > 0)
            record['round_start_threshold'] += max(1.0, record['round_start_threshold'])
        self.reject_mutation(mutate)

    def test_08_verify_rejects_inconsistent_physical_threshold(self):
        def mutate(evidence):
            record = self.owner(evidence, 'physical_threshold', lambda value:
                                isinstance(value, (int, float)) and value > 0)
            record['physical_threshold'] += max(1.0, record['physical_threshold'])
        self.reject_mutation(mutate)

    def test_09_verify_rejects_missing_resource_records(self):
        def mutate(evidence):
            record = self.owner(evidence, 'resources', lambda value:
                                isinstance(value, (dict, list)) and bool(value))
            del record['resources']
        self.reject_mutation(mutate)

    def test_10_verify_rejects_duplicate_round_id(self):
        def mutate(evidence):
            rounds = self.round_list(evidence)
            self.assertIn('round_id', rounds[0])
            rounds.append(copy.deepcopy(rounds[0]))
        self.reject_mutation(mutate)

    def test_11_verify_rejects_inconsistent_cumulative_iterations(self):
        def mutate(evidence):
            record = self.owner(evidence, 'cumulative_iterations', lambda value:
                                isinstance(value, int) and not isinstance(value, bool))
            record['cumulative_iterations'] += 1
        self.reject_mutation(mutate)


if __name__ == '__main__':
    unittest.main()
```
