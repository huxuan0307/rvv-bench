#!/usr/bin/env python3
"""最大 ULP 报告的纯函数测试；不运行目标程序或 MPFR。"""
import sys
import unittest
from decimal import ROUND_CEILING, ROUND_FLOOR, Decimal
from fractions import Fraction
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "script" / "accuracy"
sys.path.insert(0, str(SCRIPT))
try:
    import max_ulp as M
finally:
    sys.path.pop(0)


class UpdateMaxTests(unittest.TestCase):
    def test_keeps_largest_upper_bound(self):
        best = {}
        M.update_max(best, "RNE", Fraction(1, 2), Fraction(1, 3), "C1", 2048, "normal_range")
        M.update_max(best, "RNE", Fraction(3, 4), Fraction(1, 2), "C2", 2048, "normal_range")
        M.update_max(best, "RNE", Fraction(1, 4), Fraction(1, 4), "C3", 2048, "normal_range")
        self.assertEqual(best["RNE"]["upper"], Fraction(3, 4))
        self.assertEqual(best["RNE"]["sample_id"], "C2")

    def test_tie_keeps_first_sample(self):
        best = {}
        M.update_max(best, "RDN", Fraction(1), Fraction(1), "C7", 2048, "normal_range")
        M.update_max(best, "RDN", Fraction(1), Fraction(1), "C8", 2048, "normal_range")
        self.assertEqual(best["RDN"]["sample_id"], "C7")

    def test_decimal_interval_is_rigorous(self):
        value = Fraction(1, 3)
        upper = M.decimal_text(value, ROUND_CEILING)
        lower = M.decimal_text(value, ROUND_FLOOR)
        self.assertNotIn("E", upper)
        self.assertLessEqual(Decimal(lower), value)
        self.assertGreaterEqual(Decimal(upper), value)
        self.assertLess(lower, upper)

    def test_decimal_keeps_tiny_positive_upper(self):
        upper = M.decimal_text(Fraction(1, 10 ** 50), ROUND_CEILING)
        self.assertNotEqual(Decimal(upper), 0)

    def test_decimal_does_not_round_before_outward_scaling(self):
        # 1+1e-61 must not collapse to 1 at 40 places: the endpoint is at 1e-40.
        upper = M.decimal_text(Fraction(1) + Fraction(1, 10 ** 61), ROUND_CEILING)
        lower = M.decimal_text(Fraction(1) - Fraction(1, 10 ** 61), ROUND_FLOOR)
        self.assertEqual(upper, "1.0000000000000000000000000000000000000001")
        self.assertEqual(lower, "0.9999999999999999999999999999999999999999")

    def test_default_frm_is_rne(self):
        args = M.parse_args(["lanes.csv", "--oracle-dir", ".", "--profile", "perf",
                             "--functions", "expf", "--scalar"])
        self.assertEqual(args.frm, "RNE")

    def test_decimal_handles_negative_outward_rounding(self):
        value = Fraction(-1, 3)
        upper = M.decimal_text(value, ROUND_CEILING)
        lower = M.decimal_text(value, ROUND_FLOOR)
        self.assertGreaterEqual(Decimal(upper), value)
        self.assertLessEqual(Decimal(lower), value)


if __name__ == "__main__":
    unittest.main()
