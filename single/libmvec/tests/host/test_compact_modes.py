#!/usr/bin/env python3
"""单模式 scalar CSV 模式表：n16/full 与 grid 一样必须被显式支持。"""
import sys
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "script"
sys.path.insert(0, str(SCRIPT / "throughput"))
sys.path.insert(0, str(SCRIPT))
try:
    import compact_csv as M
finally:
    sys.path.pop(0)
    sys.path.pop(0)


class ScalarModeTableTests(unittest.TestCase):
    def test_n16_scalar_strict_is_one_real_mode(self):
        modes, controls, header = M.mode_table("n16", ["scalar_strict"])
        self.assertEqual(modes, ("scalar_strict",))
        self.assertEqual(controls, M.CALIBRATION_MODES)
        self.assertEqual(header, "M,scalar_strict,rdcycle,empty,copy")

    def test_full_scalar_strict_is_one_real_mode(self):
        self.assertEqual(M.mode_table("full", ["scalar_strict"])[2],
                         "M,scalar_strict,rdcycle,empty,copy")

    def test_vector_single_mode_still_requires_grid(self):
        with self.assertRaises(ValueError):
            M.mode_table("n16", ["auto_m1"])


if __name__ == "__main__":
    unittest.main()
