# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 Zhiwei Duan
"""TEST-FIRST bootstrap only; strict acceptance enforcement is unimplemented.

This minimum runner stub lets CTest reach the assertion failures before the
requested tool exists. It intentionally has ordinary unittest exit semantics;
GciReferenceTests.test_strict_runner exposes the missing strict behavior.
"""
from pathlib import Path
import sys
import unittest


if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    # Reserved argv: --expect N ID... . Count enforcement is still missing.
    unittest.main(module=None, argv=[sys.argv[0], *sys.argv[3:]], verbosity=2)
