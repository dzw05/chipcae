"""显式清单：空测试、缺用例、跳过、失败或未执行用例均非零。"""
import sys
import unittest
from test_score import ScoreAcceptance

CASES = (
    'test_hand_counted_three_versions',
    'test_review_cannot_rewrite_first',
    'test_rule_vectors',
    'test_out_of_list_and_exact_identity',
    'test_structure_validation',
    'test_encoding_json_and_read_errors',
    'test_unicode_validation',
    'test_platform_precondition',
    'test_ten_thousand_resources',
)

if __name__ == '__main__':
    actual = set(unittest.defaultTestLoader.getTestCaseNames(ScoreAcceptance))
    if not CASES or actual != set(CASES) or len(CASES) != len(set(CASES)):
        sys.exit('验收清单为空、重复或缺用例')
    suite = unittest.TestSuite(ScoreAcceptance(name) for name in CASES)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    sys.exit(0 if result.wasSuccessful() and not result.skipped
             and result.testsRun == len(CASES) else 1)
