"""The historical registry tracks required execution; it never exempts a skip.

Rows carry name, disposition (①/②/③), owner, intended job, and boolean wired.
Accept a bare row list or a versionable document with a top-level tests list.
"""

from collections import Counter
import json
from pathlib import Path
import unittest

import yaml

from acceptance_data import BASELINE, CATEGORY_1, CATEGORY_2, CATEGORY_3, DEFERRED, GROUPS


REPO = Path(__file__).resolve().parents[4]
REGISTRY = REPO / ".github/scripts/ci_skip_jobs.json"


class CleanupRegistryAcceptance(unittest.TestCase):
    def registry(self):
        self.assertTrue(REGISTRY.is_file(), "Missing 60-name required-execution registry")
        data = json.loads(REGISTRY.read_text())
        rows = data["tests"] if isinstance(data, dict) else data
        self.assertIsInstance(rows, list)
        return rows

    def test_exact_60_case_sensitive_names_and_25_30_5_dispositions(self):
        rows = self.registry()
        self.assertEqual(len(rows), 60)
        self.assertEqual(Counter(row["name"] for row in rows), Counter(BASELINE))
        self.assertEqual(Counter(row["disposition"] for row in rows), {"①": 25, "②": 30, "③": 5})
        for disposition, expected in (("①", CATEGORY_1), ("②", CATEGORY_2), ("③", CATEGORY_3)):
            self.assertEqual({row["name"] for row in rows if row["disposition"] == disposition}, expected)

    def test_every_wired_name_has_exactly_one_mandatory_job_and_owner(self):
        rows = self.registry()
        jobs = yaml.safe_load((REPO / ".github/workflows/ci.yml").read_text())["jobs"]
        active = {row["name"]: row for row in rows if row["wired"]}
        self.assertEqual(set(active), CATEGORY_1 | (CATEGORY_2 - DEFERRED))
        assigned = Counter()
        for job, expected in GROUPS.items():
            selected = {name for name, row in active.items() if row["job"] == job}
            self.assertEqual(selected, expected, job)
            assigned.update(selected)
            self.assertIn(job, jobs["ci-ok"]["needs"], job)
        self.assertEqual(assigned, Counter(active.keys()))
        for row in rows:
            self.assertIs(type(row["wired"]), bool)
            self.assertTrue(row["owner"].strip(), row["name"])
            if row["name"] in DEFERRED | CATEGORY_3:
                self.assertFalse(row["wired"], row["name"])
            if row["name"] in DEFERRED:
                self.assertTrue(row["job"], "Deferred owner fixes still need an intended job")


if __name__ == "__main__":
    unittest.main(verbosity=2)
