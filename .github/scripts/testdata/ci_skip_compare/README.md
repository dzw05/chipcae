These synthetic fixtures and tests exercise the brief's `extract` and `compare`
command line contracts. They do not import production parsing helpers or change
the existing numerical tests. The seven-test seed contains default skips and gate
passes; each test copies it to a temporary directory before changing one input.

Run only this acceptance suite from the repository root:

```sh
python3 -m unittest discover -s .github/scripts/testdata/ci_skip_compare -p 'test_*.py' -v
```

Python 3 and PyYAML (already used by CI config checks) are required. There are no
C/C++ files or dependency builds in this suite. Missing CLI entrypoints fail an
explicit assertion, so Python's missing-script exit code cannot accidentally
satisfy the input-error cases. No production stub is needed to load the tests.
The CI lint job invokes this suite explicitly because its existing `tools/`
discovery does not include this fixture directory.

Report checks permit nested sections and either name lists, records with `name`,
`names` wrappers, or name-keyed maps. Semantic sections use `S`/`skipped`,
`R`/`passed`, `U`/`disabled`, `covered`, `uncovered`,
`inconsistent`/`inconsistencies`, and `failures`/`failed`; record layout and message
wording are otherwise unconstrained. Sources and skip messages must survive in
the JSON; offending names must also appear in the human summary.

The workflow tests execute the real `ci-ok` result guard with all 16 combinations
of default/gate results. Other required jobs are successful in these fixtures.
They also check the gate's declarative trigger policy, runner, timeout and CTest
selection boundary. They do not emulate GitHub artifact downloads or claim a real
PETSc execution. Same-run artifact transport and actual timings require the later
GitHub acceptance run.
