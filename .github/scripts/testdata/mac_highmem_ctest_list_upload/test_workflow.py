"""Local acceptance checks for the four-line mac-highmem artifact change.

Run with python3 path/to/test_workflow.py. Mac artifact/run metadata acceptance
still requires a workflow run after merge; these checks never contact the Mac.
"""

from pathlib import Path
import subprocess
import unittest

import yaml


ROOT = Path(__file__).resolve().parents[4]
WORKFLOW = ".github/workflows/mac-highmem.yml"
BASE = "f799f8d8d504e8b1e2230e614e7b27b3be6fbef3"
GENERATE = 'ctest --test-dir build -N --show-only=json-v1 > "$RUNNER_TEMP/mac-highmem-tests.json"'
COPY = 'cp "$RUNNER_TEMP/mac-highmem-tests.json" build/mac-highmem-tests.json'
LIST = "ctest --test-dir build -N > build/mac-highmem-tests.txt"
EXISTING_PATHS = [
    "build/junit-highmem.xml",
    "build/junit-fvm-acceptance.xml",
    "build/junit-mpi.xml",
    "build/junit-mpi-unlabeled.xml",
    "build/junit-rest.xml",
    "build/loadavg.log",
]
NEW_PATHS = ["build/mac-highmem-tests.json", "build/mac-highmem-tests.txt"]


class MacHighmemCtestListUploadAcceptance(unittest.TestCase):
    def setUp(self):
        self.source = (ROOT / WORKFLOW).read_text(encoding="utf-8")
        self.workflow = yaml.safe_load(self.source)
        self.steps = [step for job in self.workflow["jobs"].values()
                      for step in job.get("steps", [])]

    def step(self, name):
        matches = [step for step in self.steps if step.get("name") == name]
        self.assertEqual(len(matches), 1, f"Expected one existing {name} step")
        return matches[0]

    def test_discover_preserves_json_and_lists_tests_before_partitioning(self):
        lines = self.step("Discover test partitions")["run"].splitlines()
        start = lines.index(GENERATE)
        self.assertEqual(lines[start + 1:start + 4],
                         [COPY, LIST, "python3 - <<'PY'"],
                         "Missing feature: copy JSON and emit TXT immediately before Python")
        self.assertEqual(lines[0], "set -euo pipefail")

    def test_upload_appends_lists_without_changing_existing_artifact_paths(self):
        upload = self.step("Upload test results")
        self.assertEqual(upload["with"]["path"].splitlines(), EXISTING_PATHS + NEW_PATHS,
                         "Missing feature: artifact upload must include both ctest lists")
        self.assertEqual(upload["if"], "always()")
        self.assertEqual(upload["uses"], "actions/upload-artifact@v4")
        self.assertEqual(upload["with"]["name"], "mac-highmem-results-${{ github.run_id }}")
        self.assertEqual(upload["with"]["retention-days"], 7)
        self.assertEqual(upload["with"]["if-no-files-found"], "warn")

    def test_workflow_has_exactly_four_additions_and_no_other_changes(self):
        baseline = subprocess.run(
            ["git", "show", f"{BASE}:{WORKFLOW}"], cwd=ROOT,
            capture_output=True, text=True, check=True,
        ).stdout
        # The approved delta is itself the acceptance boundary: all selection,
        # conditions, gates, cleanup and Python input must remain byte-for-byte.
        additions = ["          " + COPY + "\n", "          " + LIST + "\n"]
        additions += ["            " + path + "\n" for path in NEW_PATHS]
        remaining = self.source
        for line in additions:
            self.assertEqual(remaining.count(line), 1,
                             f"Missing feature: expected exactly one added line: {line.strip()}")
            remaining = remaining.replace(line, "", 1)
        self.assertEqual(remaining, baseline,
                         "Workflow changes exceed the four authorized additions")


if __name__ == "__main__":
    unittest.main(verbosity=2)
