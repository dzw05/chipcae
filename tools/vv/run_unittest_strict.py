# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 Zhiwei Duan
"""Run only explicit unittest method IDs, rejecting incomplete execution."""
import argparse
from pathlib import Path
import sys
import time
import unittest


class TimedResult(unittest.TextTestResult):
    def startTest(self, test):
        self.started = time.perf_counter()
        super().startTest(test)

    def stopTest(self, test):
        super().stopTest(test)
        self.stream.writeln(f"{test.id()} runner_wall_s={time.perf_counter() - self.started:.6f}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--expect", type=int, required=True)
    parser.add_argument("ids", nargs="+")
    args = parser.parse_args(argv)
    if args.expect < 1 or len(set(args.ids)) != len(args.ids):
        parser.error("positive expected count and unique method IDs required")
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    loader = unittest.TestLoader()
    suite = unittest.TestSuite()
    for name in args.ids:
        loaded = loader.loadTestsFromName(name)
        tests = list(loaded)
        if (loader.errors or len(tests) != 1 or
                not isinstance(tests[0], unittest.TestCase) or tests[0].id() != name):
            parser.error(f"not a loadable, explicit method ID: {name}")
        suite.addTests(tests)
    started = time.perf_counter()
    result = unittest.TextTestRunner(verbosity=2, resultclass=TimedResult).run(suite)
    print(f"expected={args.expect} testsRun={result.testsRun} skipped={len(result.skipped)} "
          f"expectedFailures={len(result.expectedFailures)} "
          f"unexpectedSuccesses={len(result.unexpectedSuccesses)} "
          f"errors={len(result.errors)} failures={len(result.failures)} "
          f"wall_s={time.perf_counter() - started:.6f}")
    return int(result.testsRun != args.expect or any((
        result.skipped, result.expectedFailures, result.unexpectedSuccesses,
        result.errors, result.failures)))


if __name__ == "__main__":
    sys.exit(main())
