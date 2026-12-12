#!/usr/bin/env python3
"""Report the maximum absolute ULP error per rounding mode from lane CSV.

The input is the nine-column lane CSV written by ``scalar_capture.py`` or the
vector accuracy collector.  Truth comes only from the same independent MPFR
directed enclosure used by ``mpfr_accuracy.py``; the frozen reference bits are
not used as truth.  For each selected (function, interface, lmul, frm) this tool emits the largest
rigorous upper bound over all corpus lanes, the corresponding lower bound, the
lane that produced it, and the MPFR precision.  The default and canonical frm is
RNE (round-to-nearest, ties-to-even); other modes are raw evidence only and are
not part of the reported ULP unless explicitly requested.

Because the MPFR bounds enclose the mathematical value, the reported maximum is
an upper bound.  The lower bound is printed beside it; equality at the printed
precision means the value is resolved to that precision.

Usage:
  python3 -B script/accuracy/max_ulp.py LANES.csv --oracle-dir HEADERS \
      --profile perf --functions expf --scalar
"""
from __future__ import annotations

import argparse
import csv
import gzip
import sys
from decimal import ROUND_CEILING, ROUND_FLOOR
from fractions import Fraction
from pathlib import Path

import mpfr_accuracy as core


def parse_args(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("input", help="lane CSV or .csv.gz; - reads stdin")
    ap.add_argument("--oracle-dir", required=True, help="frozen header directory")
    ap.add_argument("--profile", required=True, choices=("unit", "perf"))
    ap.add_argument("--functions", required=True, help="comma-separated function names")
    ap.add_argument("--interfaces", default="scalar" if "--scalar" in (argv or sys.argv[1:]) else "Nx,array")
    ap.add_argument("--lmuls", default="1" if "--scalar" in (argv or sys.argv[1:]) else "1,2")
    ap.add_argument("--scalar", action="store_true",
                    help="judge scalar captures: interface=scalar, lmul=1")
    ap.add_argument("--frm", default="RNE",
                    help="comma-separated frm(s) to adjudicate; default RNE "
                         "(round-to-nearest); other modes are raw-only")
    ap.add_argument("--mpfr-library", help="explicit MPFR library")
    ap.add_argument("--precisions", default="512,1024,2048")
    ap.add_argument("--output", type=Path, help="write CSV here instead of stdout")
    ap.add_argument("--allow-incomplete", action="store_true",
                    help="diagnostic mode: emit partial rows instead of failing")
    return ap.parse_args(argv)


def decimal_text(value, rounding):
    """Serialize a Fraction as a 40-place outward-rounded decimal endpoint."""
    value = value if isinstance(value, Fraction) else Fraction(value)
    scale = 10 ** 40
    negative = value < 0
    numerator = abs(value.numerator) * scale
    denominator = value.denominator
    if negative:
        rounding = ROUND_CEILING if rounding == ROUND_FLOOR else ROUND_FLOOR
    if rounding == ROUND_CEILING:
        scaled = -((-numerator) // denominator)
    elif rounding == ROUND_FLOOR:
        scaled = numerator // denominator
    else:
        raise ValueError(f"unsupported decimal rounding: {rounding}")
    if negative:
        scaled = -scaled
    sign = "-" if scaled < 0 else ""
    digits = abs(scaled)
    return f"{sign}{digits // scale}.{digits % scale:040d}"


def update_max(best, mode, upper, lower, sample_id, precision, truth_class):
    """Keep the lane with the largest upper bound; ties keep the first lane."""
    if best.get(mode) is None or upper > best[mode]["upper"]:
        best[mode] = dict(upper=upper, lower=lower, sample_id=sample_id,
                          precision=precision, truth_class=truth_class)


def max_for_group(mpfr, key, rows, precisions, modes):
    """Return {mode: record} for one lane group or {} if unjudgeable."""
    function, _interface, _lmul, sample_id = key
    x, z, _ref, _ignore = rows["RNE"]
    bounds = None
    truth_class = None
    for precision in precisions:
        status, lo, hi, _sign = mpfr.point_bounds(function, x, z, core.B32 if
                                                  core.function_sew(function) == 32 else core.B64,
                                                  precision)
        if status != "ok":
            return {}
        bounds = (lo, hi)
        truth_class = core.target_class(bounds, core.B32 if
                                        core.function_sew(function) == 32 else core.B64)
    if truth_class not in core.NUMERICAL_CATEGORIES:
        return {}
    fmt = core.B32 if core.function_sew(function) == 32 else core.B64
    best = {}
    for mode in modes:
        got = rows[mode][3]
        if got is None or core.ieee_kind(got, fmt) not in ("normal", "subnormal", "zero"):
            continue
        state, _spacing, upper, lower = core.ulp_interval(
            core.ieee_fraction(got, fmt), bounds, fmt)
        if state != "ok":
            continue
        update_max(best, mode, upper, lower, sample_id, precision, truth_class)
    return best


def load_rows(path):
    if str(path) == "-":
        return csv.DictReader(sys.stdin)
    handle = gzip.open(path, "rt", newline="") if str(path).endswith(".gz") else open(path, newline="", encoding="utf-8")
    return csv.DictReader(handle)


def main(argv=None):
    args = parse_args(argv)
    functions = [value.strip() for value in args.functions.split(",") if value.strip()]
    if not functions:
        raise SystemExit("--functions must be nonempty")
    interfaces = tuple(value.strip() for value in args.interfaces.split(",") if value.strip())
    lmuls = tuple(value.strip() for value in args.lmuls.split(",") if value.strip())
    modes = tuple(value.strip() for value in args.frm.split(",") if value.strip())
    if not modes or any(mode not in core.MODES for mode in modes):
        raise SystemExit(f"--frm must be a nonempty subset of {','.join(core.MODES)}")
    precisions = tuple(int(value) for value in args.precisions.split(","))
    if not precisions or any(a >= b for a, b in zip(precisions, precisions[1:])) or precisions[-1] > 16384:
        raise SystemExit("--precisions must strictly increase up to 16384")
    oracles = core.load_oracles(Path(args.oracle_dir), args.profile, functions)
    expected = {}
    for function in functions:
        for interface in interfaces:
            for lmul in lmuls:
                expected[(function, interface, lmul)] = len(oracles[function][0])
    best = {}
    errors = []
    groups_seen = 0
    mpfr = core.MPFR(args.mpfr_library)
    for key, rows in core.groups(load_rows(args.input), expected, core.MODES):
        groups_seen += 1
        found = max_for_group(mpfr, key, rows, precisions, modes)
        scope = (key[0], key[1], key[2])
        if not found:
            errors.append(f"{key}: no adjudicable lane (truth or result non-finite/cross-binade)")
            continue
        missing = [mode for mode in modes if mode not in found]
        if missing:
            errors.append(f"{key}: missing adjudicated modes {','.join(missing)}")
        for mode, record in found.items():
            scope_best = best.setdefault(scope, {})
            update_max(scope_best, mode, record["upper"], record["lower"],
                       record["sample_id"], record["precision"], record["truth_class"])
    expected_groups = sum(len(oracles[function][0]) for function in functions)
    if groups_seen != expected_groups:
        errors.append(f"group coverage: expected {expected_groups} samples, saw {groups_seen}")
    if errors and not args.allow_incomplete:
        for error in errors[:20]:
            print(f"max_ulp: {error}", file=sys.stderr)
        print(f"max_ulp: incomplete ({len(errors)} problems); use --allow-incomplete for diagnostics",
              file=sys.stderr)
        return 2
    out = sys.stdout if args.output is None else open(args.output, "w", newline="", encoding="utf-8")
    try:
        writer = csv.writer(out, lineterminator="\n")
        writer.writerow(("function", "interface", "lmul", "frm",
                         "max_abs_error_ulp_upper", "max_abs_error_ulp_lower",
                         "sample_id", "precision", "truth_class"))
        for (function, interface, lmul), records in sorted(best.items()):
            for mode in modes:
                record = records.get(mode)
                if record is None:
                    continue
                writer.writerow((function, interface, lmul, mode,
                                 decimal_text(record["upper"], ROUND_CEILING),
                                 decimal_text(record["lower"], ROUND_FLOOR),
                                 record["sample_id"], record["precision"],
                                 record["truth_class"]))
    finally:
        if out is not sys.stdout:
            out.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
