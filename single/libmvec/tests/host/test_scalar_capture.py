#!/usr/bin/env python3
"""Host-only tests for the scalar_strict accuracy capture contract."""
import contextlib
import importlib.util
import io
import csv
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch as _module_patch


def _load(name, relative):
    path = Path(__file__).resolve().parents[2] / "script" / relative
    spec = importlib.util.spec_from_file_location("_libmvec_scalar_" + name, path)
    module = importlib.util.module_from_spec(spec)
    with _module_patch.dict(sys.modules, {spec.name: module}):
        spec.loader.exec_module(module)
    return module


capture = _load("capture", "accuracy/scalar_capture.py")
mpfr = _load("mpfr", "accuracy/mpfr_accuracy.py")


class HeaderTest(unittest.TestCase):
    def test_frozen_header_is_read_by_name_and_count(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "demo.h"
            path.write_text(
                "#define DATA_COUNT 2\n"
                "static const uint32_t input_bits[DATA_COUNT] = {0x3f800000U,0x40000000U};\n"
                "static const uint32_t reference_bits[DATA_COUNT] = {0x402df854U,0x40d9e000U};\n",
                encoding="ascii")
            width, count, inputs, references = capture.header_values(path)
        self.assertEqual((width, count, inputs), (32, 2, [0x3f800000, 0x40000000]))
        self.assertEqual(references, [0x402df854, 0x40d9e000])

    def test_header_count_mismatch_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "demo.h"
            path.write_text(
                "#define DATA_COUNT 3\n"
                "static const uint32_t input_bits[DATA_COUNT] = {0x3f800000U,0x40000000U};\n"
                "static const uint32_t reference_bits[DATA_COUNT] = {0x402df854U,0x40d9e000U};\n",
                encoding="ascii")
            with self.assertRaisesRegex(SystemExit, "array length"):
                capture.header_values(path)


class ScalarGroupsTest(unittest.TestCase):
    def rows(self, lmul="1"):
        out = io.StringIO()
        writer = csv.writer(out, lineterminator="\n")
        writer.writerow(mpfr.FIELDS)
        for frm in mpfr.MODES:
            writer.writerow(("expf", "scalar", lmul, "C0", frm,
                             "0x3f800000", "", "0x402df854", "0x402df854"))
        out.seek(0)
        return out

    def test_scalar_interface_is_accepted(self):
        groups = list(mpfr.groups(csv.DictReader(self.rows()),
                                  {("expf", "scalar", "1"): 1}))
        self.assertEqual(len(groups), 1)
        self.assertEqual(groups[0][0], ("expf", "scalar", "1", "C0"))

    def test_scalar_requires_lmul_one(self):
        with self.assertRaisesRegex(ValueError, "scalar interface requires lmul 1"):
            list(mpfr.groups(csv.DictReader(self.rows("2")),
                             {("expf", "scalar", "2"): 1}))


class ScalarCliTest(unittest.TestCase):
    def test_scalar_cli_uses_mpfr_without_cell_gate(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            header = root / "expf.h"
            header.write_text(
                "#define DATA_COUNT 1\n"
                "static const uint32_t input_bits[DATA_COUNT] = {0x00000000U};\n"
                "static const uint32_t reference_bits[DATA_COUNT] = {0x3f800000U};\n",
                encoding="ascii")
            lanes = root / "lanes.csv"
            with lanes.open("w", newline="", encoding="utf-8") as stream:
                writer = csv.writer(stream, lineterminator="\n")
                writer.writerow(mpfr.FIELDS)
                for frm in mpfr.MODES:
                    writer.writerow(("expf", "scalar", "1", "C0", frm,
                                     "0x00000000", "", "0x3f800000", "0x3f800000"))
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                status = mpfr.main([
                    str(lanes), "--oracle-dir", str(root), "--profile", "perf",
                    "--functions", "expf", "--interfaces", "scalar",
                    "--lmuls", "1", "--scalar"])
        self.assertEqual(status, 0, err.getvalue())
        self.assertIn("expf,scalar,1,corpus_C", out.getvalue())
        self.assertIn("interfaces=scalar", err.getvalue())


if __name__ == "__main__":
    unittest.main()
