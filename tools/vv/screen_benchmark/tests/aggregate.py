# SPDX-License-Identifier: Apache-2.0
"""One CTest entry; every subtest executes, failures never turn into skips."""
import argparse
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import unittest


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--float-vectors", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    os.environ["SCREEN_VV_OUTPUT"] = str(args.output.resolve())
    # Run C++20 binary64 oracle, independently checking exact boundary representation.
    process = subprocess.run([str(args.float_vectors.resolve())], capture_output=True, text=True, check=True)
    vectors = json.loads(process.stdout)
    expected = [v for t in (3e-10, 1e-8, 1e-9, 1e-6, 1e-5, 1e-12, 1.8, 0.1)
                for v in (math.nextafter(t, 0), t, math.nextafter(t, math.inf))]
    if len(vectors) != len(expected):
        raise AssertionError("Incomplete C++ boundary oracle")
    for vector, value in zip(vectors, expected):
        bits = struct.unpack(">Q", struct.pack(">d", value))[0]
        if int(vector["bits"], 16) != bits or struct.pack(">d", vector["value"]) != struct.pack(">d", value):
            raise AssertionError("C++/Python binary64 boundary disagreement")
    modules = ("test_mutations", "test_generation", "test_replay", "test_checks")
    suites = [unittest.defaultTestLoader.loadTestsFromName(module) for module in modules]
    counts = {name: suite.countTestCases() for name, suite in zip(modules, suites)}
    if not all(counts.values()):
        raise AssertionError(f"Empty required suite: {counts}")
    result = unittest.TextTestRunner(verbosity=2).run(unittest.TestSuite(suites))
    summary = {"schema": "screen-benchmark-tdd/1", "executed": result.testsRun,
               "discovered_by_suite": counts, "failures": len(result.failures),
               "errors": len(result.errors), "skipped": len(result.skipped),
               "boundary_oracle_vectors": len(vectors),
               "acceptance_status": "PASS" if result.wasSuccessful() and not result.skipped else "FAIL",
               "formal_product_acceptance": False}
    (args.output / "tdd-summary.json").write_text(json.dumps(summary, indent=2)+"\n")
    print(json.dumps(summary), flush=True)
    return 0 if result.wasSuccessful() and not result.skipped and result.testsRun == sum(counts.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
