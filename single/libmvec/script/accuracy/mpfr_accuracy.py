#!/usr/bin/env python3
"""Compare observed rounding modes to MPFR-enclosed mathematical truth.

Input CSV (file or standard input) has the header
function,interface,lmul,sample_id,frm,x_bits,z_bits,y_bits,ref_bits. Each
(function,interface,lmul,sample_id) group must consist of five consecutive
rows, one per frm; all IDs in each (function,interface,lmul) block must be
contiguous. ref_bits is optional per group; unary z_bits must be empty. Bit
fields use exactly 8/16 hexadecimal digits, with an optional 0x prefix. A
final optional rne_ref_ulp column is validated but never used as truth.

Only host MPFR, Python's standard library, and the actual observed output bits
are used. No target execution, temporary file, or Python binary float is used.
The ctypes ABI is restricted to the validated standard LP64 MPFR/GMP ABI;
--mpfr-library is not a promise that arbitrary builds or ABIs are compatible.
The output is CSV on stdout; metadata and every reference mismatch go to stderr.
Set PYTHONDONTWRITEBYTECODE or run python3 -B in read-only environments.

RNE truth gate mode (--samples N --max-ulp T, both required, --profile unit)
judges each RNE observation against the actual MPFR directed enclosure of the
mathematical value instead of the frozen rounded reference.  Corpus sample
C<i> maps to frozen header index i * total // N, so a 1G-budget subsample is
deterministic and still identity-checked; S samples are this capture's
special/boundary lanes and are judged per lane too.  The frozen reference is
kept only as input identity and as one diagnostic column.  The gate summary
CSV goes to stdout; per-lane non-pass records go to stderr. Use --capture-complete with
rounding_accuracy.py analyze output to bind the gate to the validated capture.

`--generate-headers` is a separate, host-only mode that rebuilds the quartet
(atan/acos/log10/atan2) frozen headers from a caller-supplied frozen corpus CSV
with the historical columns function,idx,class,y_bits,x_bits. It uses the same
point_bounds()/RNE convergence path as the truth gate and never synthesizes the
historical corpus or claims to have regenerated it.
"""
from __future__ import annotations

import argparse
import collections
import csv
import ctypes
import ctypes.util
from dataclasses import dataclass
from fractions import Fraction
import hashlib
import gzip
import re
import sys
from pathlib import Path

FIELDS = ("function", "interface", "lmul", "sample_id", "frm", "x_bits", "z_bits", "y_bits", "ref_bits")
# Historical quartet-generator corpus schema: idx/class are identity and
# selection metadata; y_bits is the first atan2 operand, x_bits the second.
CORPUS_FIELDS = ("function", "idx", "class", "y_bits", "x_bits")
MODES = ("RNE", "RTZ", "RDN", "RUP", "RMM")
FUNCTIONS = ("sin", "cos", "log", "logf", "exp", "expf", "pow")
# The MPFR oracle covers these four functions too (b013a71 extension).  They
# are opt-in selections: the default --functions stays the legacy seven so
# existing CLI behavior and oracle directories remain unchanged.
EXTRA_FUNCTIONS = ("atan", "acos", "log10", "atan2")
# Opt-in f32 VLA Nx cell functions (cosf).  The default FUNCTIONS stays the
# legacy seven and the legacy analyzer rejects these names, so registering them
# here only enables the explicit `--cell-gate` path and the MPFR oracle table.
CELL_FUNCTIONS = ("cosf",)
ALL_FUNCTIONS = FUNCTIONS + EXTRA_FUNCTIONS + CELL_FUNCTIONS
# Registration of the true-value MPFR entry point per collected function name.
# `cosf` is an f32 format, not a separate MPFR function: the B32 Format carries
# the width and precision, so the oracle is plain mpfr_cos.
TRUTH_SYMBOL = {"expf": "exp", "logf": "log", "cosf": "cos"}
# Two-real-operand functions: z_bits is the second operand (pow base/exp,
# atan2 y/x).
BINARY = ("pow", "atan2")
# Frozen experiment identities, not inputs inferred from the current directory.
UNIT = {
    "sin": ("trigvec-unit-data.h", 103084, "247d2680e11043be5dd3c7a77639c948071362a68f44980fb8e38d148d1bae6d", "trig_unit_input", None, "trig_unit_sin"),
    "cos": ("trigvec-unit-data.h", 103084, "247d2680e11043be5dd3c7a77639c948071362a68f44980fb8e38d148d1bae6d", "trig_unit_input", None, "trig_unit_cos"),
    "log": ("log-unit.h", 104965, "e07f8f882e82a1000fe2e785199bf0ebba2872e1f6a900decb0ccd2217b5e208", "unit_input", None, "unit_reference"),
    "logf": ("logf-unit.h", 101385, "f5f37d8873c667f8e3a0c8c3576c1c93535695b04069ee352d6f16fbbe7ce1d1", "unit_input", None, "unit_reference"),
    "exp": ("exp-unit.h", 102039, "86b1414a952b04f5e30f62ba78e441dfc11b51f83a3fa65889c84e354cf64274", "unit_input", None, "unit_reference"),
    "expf": ("expf-unit.h", 100608, "d70e24909b2b1d2203e5d382b9643a427f90cc58f2747232b0fc81b334538106", "unit_input", None, "unit_reference"),
    "pow": ("powvec_unit_data.h", 124238, "a4dbbb9daea603282f8f4df2734cf18e1075fc5adaff02c2a4fb7e5ff187898e", "powvec_unit_x", "powvec_unit_z", "powvec_unit_reference"),
    "atan": ("atan.h", 1024, "8a04a576598909c1212e54395e285f770477d13af41d055a17fd47188945469f", "input_bits", None, "reference_bits"),
    "acos": ("acos.h", 1024, "8db89b881800aa8de5c6ed36382cd0247aee1fc7d1eb3ea78ced9057e6222b28", "input_bits", None, "reference_bits"),
    "log10": ("log10.h", 1024, "65edb80043ef74474bdb5bac3ab1f8cda4d1e1be0fbf0ca2bebbf0d2941523a6", "input_bits", None, "reference_bits"),
    "atan2": ("atan2.h", 1024, "3f49c37d21c34814ff107d5440897a474975008da84c006db4ba01ad8298eb00", "input_bits", "second_bits", "reference_bits"),
}
PERF_HASH = {
    "sin": "b11fcecdf5ff37e6c480a7a7fe2d749c2e15884bd36b3e82bba9b91d32f5090e",
    "cos": "7e15440503cf2390d746f22770934be6b2c1fd18abe7d2308fa4bc19649ad82f",
    "log": "082b728a147dc0aa8a954fc9dcd4b8c9786691240f2a669c1d3a2248a966c5b3",
    "logf": "e4882a26a71fc1ede17d0fce2bd4dd7de066e0905d6f3e4ae2a28e696b8a3930",
    "exp": "ff3a201b449ae48cb1042075245e9d356602c255aecf34d4d31b4ad802115f25",
    "expf": "27e6ab96bab056ba8306820143465bf84d38ebe0d596a098c8543d9add598c7e",
    "pow": "209978106882fd781cf10e83f003d1bb644600e2460e607597bdb21f05a59978",
}
NUMERICAL_CATEGORIES = ("normal_range", "subnormal_range", "below_minsubnormal", "cross_minsubnormal", "exact_zero")
RNDD, RNDU, RNDN = 3, 2, 0  # MPFR's enum, NOT RISC-V frm encodings.


@dataclass(frozen=True)
class Format:
    width: int
    frac: int
    expbits: int
    bias: int

    @property
    def sign(self):
        return 1 << (self.width - 1)

    @property
    def expmask(self):
        return (1 << self.expbits) - 1

    @property
    def maxfinite(self):
        return ((self.expmask - 1) << self.frac) | ((1 << self.frac) - 1)

    @property
    def minnormal(self):
        return power2(1 - self.bias)

    @property
    def minsubnormal(self):
        return power2(1 - self.bias - self.frac)


B32 = Format(32, 23, 8, 127)
B64 = Format(64, 52, 11, 1023)


def power2(exponent):
    return Fraction(1 << exponent, 1) if exponent >= 0 else Fraction(1, 1 << -exponent)


def ieee_kind(bits, fmt):
    exp = (bits >> fmt.frac) & fmt.expmask
    mant = bits & ((1 << fmt.frac) - 1)
    if exp == fmt.expmask:
        return "nan" if mant else "inf"
    if exp == 0:
        return "subnormal" if mant else "zero"
    return "normal"


def ieee_detailed_kind(bits, fmt):
    kind = ieee_kind(bits, fmt)
    if kind == "nan":
        quiet = bool(bits & (1 << (fmt.frac - 1)))
        return "qnan" if quiet else "snan"
    if kind in ("zero", "inf", "subnormal"):
        return ("negative_" if bits & fmt.sign else "positive_") + kind
    return "negative_normal" if bits & fmt.sign else "positive_normal"


def ieee_fraction(bits, fmt):
    """Exact real represented by a finite IEEE bit pattern; zero loses its sign."""
    exp = (bits >> fmt.frac) & fmt.expmask
    mant = bits & ((1 << fmt.frac) - 1)
    if exp == fmt.expmask:
        raise ValueError("NaN or infinity has no finite fraction")
    if exp:
        mant |= 1 << fmt.frac
        exponent = exp - fmt.bias - fmt.frac
    else:
        exponent = 1 - fmt.bias - fmt.frac
    if bits & fmt.sign:
        mant = -mant
    return mant * power2(exponent)


def nearest_integer_even(n, d):
    q, r = divmod(n, d)
    twice = 2 * r
    return q + (twice > d or (twice == d and q & 1))


def floor_log2_fraction(value):
    assert value > 0
    n, d = value.numerator, value.denominator
    e = n.bit_length() - d.bit_length()
    return e if value >= power2(e) else e - 1


def round_rne_bits(value, fmt, zero_negative=False):
    """Round an exact Fraction to IEEE RNE, including overflow and subnormals."""
    sign = fmt.sign if value < 0 or (not value and zero_negative) else 0
    value = abs(value)
    if not value:
        return sign
    e = floor_log2_fraction(value)
    emin = 1 - fmt.bias
    emax = fmt.bias
    quantum = power2(max(e, emin) - fmt.frac)
    scaled = value / quantum
    q = nearest_integer_even(scaled.numerator, scaled.denominator)
    if e < emin:
        if q < (1 << fmt.frac):
            return sign | q
        return sign | (1 << fmt.frac)
    if q == 1 << (fmt.frac + 1):
        e += 1
        q >>= 1
    if e > emax:
        return sign | (fmt.expmask << fmt.frac)
    return sign | ((e + fmt.bias) << fmt.frac) | (q - (1 << fmt.frac))


class MpfrStruct(ctypes.Structure):
    # MPFR 4 ABI on this LP64 host: mpfr_prec_t/mpfr_exp_t are long,
    # mpfr_sign_t is int, and the final member is an mp_limb_t pointer.
    _fields_ = [("prec", ctypes.c_long), ("sign", ctypes.c_int),
                ("exp", ctypes.c_long), ("limbs", ctypes.c_void_p)]


class MPFR:
    def __init__(self, library=None):
        path = library or ctypes.util.find_library("mpfr")
        if not path:
            raise RuntimeError("libmpfr was not found")
        self.path = path
        self.lib = ctypes.CDLL(path)
        p = ctypes.POINTER(MpfrStruct)
        long, integer = ctypes.c_long, ctypes.c_int

        def bind(name, args, result):
            function = getattr(self.lib, name)
            function.argtypes, function.restype = args, result
            return function

        self.init = bind("mpfr_init2", [p, long], None)
        self.clear = bind("mpfr_clear", [p], None)
        self.set_str = bind("mpfr_set_str", [p, ctypes.c_char_p, integer, integer], integer)
        self.mul_2si = bind("mpfr_mul_2si", [p, p, long, integer], integer)
        self.set_zero = bind("mpfr_set_zero", [p, integer], None)
        self.set_nan = bind("mpfr_set_nan", [p], None)
        self.set_inf = bind("mpfr_set_inf", [p, integer], None)
        self.get_str = bind("mpfr_get_str", [ctypes.c_void_p, ctypes.POINTER(long), integer,
                                            ctypes.c_size_t, p, integer], ctypes.c_void_p)
        self.free_str = bind("mpfr_free_str", [ctypes.c_void_p], None)
        self.nan_p = bind("mpfr_nan_p", [p], integer)
        self.inf_p = bind("mpfr_inf_p", [p], integer)
        self.zero_p = bind("mpfr_zero_p", [p], integer)
        self.signbit = bind("mpfr_signbit", [p], integer)
        self.get_exp = bind("mpfr_get_exp", [p], long)
        self.clear_flags = bind("mpfr_clear_flags", [], None)
        self.underflow_p = bind("mpfr_underflow_p", [], integer)
        self.overflow_p = bind("mpfr_overflow_p", [], integer)
        self.get_emin = bind("mpfr_get_emin", [], long)
        self.get_emax = bind("mpfr_get_emax", [], long)
        get_version = bind("mpfr_get_version", [], ctypes.c_char_p)
        self.version = get_version().decode("ascii")
        self.ops = {}
        for name in ALL_FUNCTIONS:
            symbol = TRUTH_SYMBOL.get(name, name)
            args = [p, p, p, integer] if name in BINARY else [p, p, integer]
            self.ops[name] = bind("mpfr_" + symbol, args, integer)
        if ctypes.sizeof(ctypes.c_void_p) != 8 or ctypes.sizeof(long) != 8:
            raise RuntimeError("ctypes MPFR binding requires an LP64 host")

    def new(self, precision):
        result = MpfrStruct()
        self.init(ctypes.byref(result), precision)
        return result

    def set_ieee(self, target, bits, fmt):
        exp = (bits >> fmt.frac) & fmt.expmask
        mant = bits & ((1 << fmt.frac) - 1)
        if exp == fmt.expmask:
            raise ValueError("set_ieee only accepts finite inputs")
        if not exp and not mant:
            self.set_zero(ctypes.byref(target), -1 if bits & fmt.sign else 1)
            return
        if exp:
            mant |= 1 << fmt.frac
            exponent = exp - fmt.bias - fmt.frac
        else:
            exponent = 1 - fmt.bias - fmt.frac
        if bits & fmt.sign:
            mant = -mant
        # set_str returns 0 on successful parsing, not exactness. The input
        # integer has at most 53 significant bits; target.prec is >=64, so
        # it is exactly representable regardless of the rounding direction.
        if target.prec < 64 or abs(mant).bit_length() > target.prec:
            raise RuntimeError("insufficient precision for exact input integer")
        if self.set_str(ctypes.byref(target), str(mant).encode("ascii"), 10, RNDN):
            raise RuntimeError("input integer string could not be parsed")
        if self.mul_2si(ctypes.byref(target), ctypes.byref(target), exponent, RNDN):
            raise RuntimeError("input scaling was not represented exactly")

    def as_fraction(self, value):
        if self.nan_p(ctypes.byref(value)) or self.inf_p(ctypes.byref(value)):
            raise ValueError("non-finite MPFR endpoint")
        if self.zero_p(ctypes.byref(value)):
            return Fraction(0)
        exponent = ctypes.c_long()
        ptr = self.get_str(None, ctypes.byref(exponent), 16, 0, ctypes.byref(value), RNDN)
        if not ptr:
            raise MemoryError("mpfr_get_str failed")
        try:
            digits = ctypes.string_at(ptr).decode("ascii")
        finally:
            self.free_str(ptr)
        negative = digits.startswith("-")
        digits = digits.lstrip("-")
        mant = int(digits, 16)
        if negative:
            mant = -mant
        # mpfr_get_str returns 0.<digits>_16 * 16**exponent exactly
        # for a power-of-two base and n=0 (enough digits to recover precision).
        return mant * power2(4 * (exponent.value - len(digits)))

    def bounds(self, function, xbits, zbits, fmt, precision):
        """Return ((lo,hi), signs, status); MPFR range flags are never ignored."""
        x, z, lower, upper = [self.new(precision) for _ in range(4)]
        values = (x, z, lower, upper)
        try:
            self.set_ieee(x, xbits, fmt)
            if function in BINARY:
                self.set_ieee(z, zbits, fmt)
            results, flags = [], []
            for out, rnd in ((lower, RNDD), (upper, RNDU)):
                self.clear_flags()
                if function in BINARY:
                    ternary = self.ops[function](ctypes.byref(out), ctypes.byref(x), ctypes.byref(z), rnd)
                else:
                    ternary = self.ops[function](ctypes.byref(out), ctypes.byref(x), rnd)
                flags.append((bool(self.underflow_p()), bool(self.overflow_p())))
                results.append(ternary)
            if any(f[0] for f in flags):
                return None, None, "mpfr_underflow"
            if any(f[1] for f in flags):
                return None, None, "mpfr_overflow"
            if self.nan_p(ctypes.byref(lower)) or self.nan_p(ctypes.byref(upper)):
                return None, None, "math_nan"
            if self.inf_p(ctypes.byref(lower)) or self.inf_p(ctypes.byref(upper)):
                return None, None, "math_inf"
            # MPFR can represent values far beyond IEEE, with exponents near
            # 2**30. Never materialize a Python integer with that many bits.
            # e > 4096 proves |v| > max finite binary64; e < -4096
            # proves |v| < minimum subnormal. These limits are conservative
            # for binary32 too. Mixed, opposite-sign or zero endpoints remain
            # unresolved; an exponent outside this bound never becomes a
            # Python shift of billions of bits.
            nonzero = [v for v in (lower, upper) if not self.zero_p(ctypes.byref(v))]
            exponents = [self.get_exp(ctypes.byref(v)) for v in nonzero]
            same_sign = (len(nonzero) == 2 and
                         bool(self.signbit(ctypes.byref(lower))) == bool(self.signbit(ctypes.byref(upper))))
            if exponents and max(exponents) > 4096:
                return None, None, ("extreme_large_guard" if same_sign and min(exponents) > 4096 else "cross_extreme_guard")
            if exponents and min(exponents) < -4096:
                return None, None, ("extreme_tiny_guard" if same_sign and max(exponents) < -4096 else "cross_extreme_guard")
            lo, hi = self.as_fraction(lower), self.as_fraction(upper)
            if lo > hi:
                raise RuntimeError("MPFR lower bound exceeds upper bound")
            signs = (bool(self.signbit(ctypes.byref(lower))), bool(self.signbit(ctypes.byref(upper))))
            return (lo, hi), signs, "ok"
        finally:
            for value in values:
                self.clear(ctypes.byref(value))

    def set_ieee_all(self, target, bits, fmt):
        """Set any IEEE value, including NaN and infinity, exactly into MPFR."""
        exp = (bits >> fmt.frac) & fmt.expmask
        mant = bits & ((1 << fmt.frac) - 1)
        if exp == fmt.expmask:
            if mant:
                self.set_nan(ctypes.byref(target))
            else:
                self.set_inf(ctypes.byref(target), -1 if bits & fmt.sign else 1)
            return
        self.set_ieee(target, bits, fmt)

    def point_bounds(self, function, xbits, zbits, fmt, precision):
        """Enclose the exact result with directed MPFR and bounded Fractions.

        A tiny, nonzero MPFR endpoint is rounded *outward* for serialization,
        never relabeled as exact zero. Target overflow requires proof from the
        endpoint nearer zero, not merely a large outward endpoint or MPFR flag.
        """
        x, z, lower, upper = [self.new(precision) for _ in range(4)]
        values = (x, z, lower, upper)
        try:
            self.set_ieee_all(x, xbits, fmt)
            if function in BINARY:
                self.set_ieee_all(z, zbits, fmt)
            operands = (x, z) if function in BINARY else (x,)
            flags = []
            ends = (lower, upper)
            for out, rnd in zip(ends, (RNDD, RNDU)):
                self.clear_flags()
                self.ops[function](ctypes.byref(out), *(ctypes.byref(v) for v in operands), rnd)
                flags.append((bool(self.underflow_p()), bool(self.overflow_p())))
            signs = tuple(-1 if self.signbit(ctypes.byref(v)) else 1 for v in ends)
            sign = signs[0] if signs[0] == signs[1] else None
            nan = tuple(bool(self.nan_p(ctypes.byref(v))) for v in ends)
            inf = tuple(bool(self.inf_p(ctypes.byref(v))) for v in ends)
            zero = tuple(bool(self.zero_p(ctypes.byref(v))) for v in ends)
            underflow, overflow = (any(f[i] for f in flags) for i in (0, 1))
            if any(nan):
                status = "math_nan" if all(nan) and not (underflow or overflow) else "mpfr_nan_unresolved"
                return status, None, None, None
            if all(inf) and sign and not (underflow or overflow):
                return "math_inf", None, None, sign
            if all(zero):
                status = "math_zero" if sign and not (underflow or overflow) else "zero_sign_unresolved"
                return status, None, None, sign
            exponents = tuple(None if i or z else self.get_exp(ctypes.byref(v))
                              for v, i, z in zip(ends, inf, zero))
            near = exponents[0 if sign == 1 else 1]
            # Both IEEE formats are far inside this guard. Do not construct
            # integers with bit counts proportional to MPFR's exponent range.
            if sign and near is not None and near > 4096:
                return "target_overflow", None, None, sign
            if any(inf) or overflow or any(e is not None and e > 4096 for e in exponents):
                return "overflow_enclosure_unresolved", None, None, None
            if underflow and self.get_emin() >= -4096:
                return "mpfr_underflow_range_unresolved", None, None, None
            tiny = power2(-4096) if any(e is not None and e < -4096 for e in exponents) else None
            bounds = []
            for i, (v, e) in enumerate(zip(ends, exponents)):
                if e is not None and e < -4096:
                    # Lower negative and upper positive endpoints move away
                    # from zero; the other two move to zero.
                    bounds.append(signs[i] * tiny if signs[i] == (-1, 1)[i] else Fraction(0))
                else:
                    bounds.append(self.as_fraction(v))
            lo, hi = bounds
            if lo > hi:
                raise RuntimeError("MPFR lower bound exceeds upper bound")
            return "ok", lo, hi, sign
        finally:
            for value in values:
                self.clear(ctypes.byref(value))


def target_class(bounds, fmt):
    lo, hi = bounds
    if lo == hi == 0:
        return "exact_zero"
    if lo <= 0 <= hi:
        return "cross_zero"
    abslo, abshi = (lo, hi) if lo > 0 else (-hi, -lo)
    maximum = ieee_fraction(fmt.maxfinite, fmt)
    if abslo > maximum:
        return "outside_target_range"
    if abshi > maximum:
        return "cross_target_range"
    if abshi < fmt.minsubnormal:
        return "below_minsubnormal"
    if abslo < fmt.minsubnormal <= abshi:
        return "cross_minsubnormal"
    if abshi < fmt.minnormal:
        return "subnormal_range"
    if abslo < fmt.minnormal <= abshi:
        return "cross_minnormal"
    return "normal_range"


def compare_closeness(a, b, bounds):
    """Prove whether a is closer than b to every real in [lo,hi]."""
    lo, hi = bounds
    if a == b:
        return "tie"
    midpoint = (a + b) / 2
    if lo == hi == midpoint:
        return "tie"
    if lo <= midpoint <= hi:
        return "unresolved"
    a_is_lower = a < b
    a_wins = (hi < midpoint) if a_is_lower else (lo > midpoint)
    return "closer" if a_wins else "worse"


def reference_status(bounds, signs, fmt, reference):
    if reference is None:
        return "absent"
    lo, hi = bounds
    left = round_rne_bits(lo, fmt, signs[0])
    right = round_rne_bits(hi, fmt, signs[1])
    if left != right:
        if left & ~fmt.sign == 0 and right & ~fmt.sign == 0:
            return "zero_sign_unresolved"
        return "unresolved"
    if left == reference:
        return "match"
    if left & ~fmt.sign == 0 and reference & ~fmt.sign == 0:
        return "zero_sign_mismatch"
    return "mismatch"


def ulp_interval(value, bounds, fmt):
    """Exact spacing and closed |value-truth| bounds in ULP.

    Returns (status, spacing, upper, lower) where status is "ok" only when
    the whole truth interval shares one spacing.  Spacing is
    2**(floor(log2(|truth|))-fracbits) for a normal truth and minsubnormal
    for subnormal/below-min-subnormal or exact-zero truth.  An interval
    touching zero or two binades has no single spacing and returns
    "cross_zero"/"cross_binade".
    """
    lo, hi = bounds
    if lo == hi == 0:
        spacing = fmt.minsubnormal
    elif lo <= 0 <= hi:
        return "cross_zero", None, None, None
    else:
        abslo, abshi = (lo, hi) if lo > 0 else (-hi, -lo)
        if abslo >= fmt.minnormal:
            elo, ehi = floor_log2_fraction(abslo), floor_log2_fraction(abshi)
            if elo != ehi:
                return "cross_binade", None, None, None
            spacing = power2(elo - fmt.frac)
        elif abshi < fmt.minnormal:
            spacing = fmt.minsubnormal
        else:
            return "cross_binade", None, None, None
    upper = max(abs(value - lo), abs(value - hi)) / spacing
    lower = (Fraction(0) if lo <= value <= hi else min(abs(value - lo), abs(value - hi))) / spacing
    return "ok", spacing, upper, lower


def ulp_error_bin(value, bounds, fmt):
    """A rigorously enclosed |output-truth|/spacing histogram category.

    Boundaries use closed bins, assigning a value exactly at a cut to the
    lower bin.  A truth interval touching two binades (even on an endpoint)
    is not assigned a spacing.  A lower/upper error crossing a cut is
    unresolved.
    """
    state, spacing, upper, lower = ulp_interval(value, bounds, fmt)
    if state != "ok":
        return state
    if upper == 0:
        return "zero"
    cuts = ((Fraction(1, 2), "le_0.5"), (Fraction(1), "le_1"),
            (Fraction(2), "le_2"), (Fraction(4), "le_4"))
    previous = Fraction(0)
    for threshold, label in cuts:
        if lower > previous and upper <= threshold:
            return label
        previous = threshold
    if lower > 4:
        return "gt_4"
    return "unresolved"


def certify_interval(value, bounds, fmt):
    """Bound ULP error even across zero, binades or the subnormal boundary."""
    lo, hi = bounds
    abslo = min(abs(lo), abs(hi)) if (lo > 0 or hi < 0) else Fraction(0)
    abshi = max(abs(lo), abs(hi))

    def spacing(magnitude):
        if magnitude < fmt.minnormal:
            return fmt.minsubnormal
        return power2(floor_log2_fraction(magnitude) - fmt.frac)

    smallest, largest = spacing(abslo), spacing(abshi)
    upper = max(abs(value - lo), abs(value - hi)) / smallest
    lower = (Fraction(0) if lo <= value <= hi
             else min(abs(value - lo), abs(value - hi)) / largest)
    return smallest, upper, lower


def parse_bits(text, fmt, field, optional=False):
    if text == "" and optional:
        return None
    pattern = rf"(?:0[xX])?[0-9a-fA-F]{{{fmt.width // 4}}}"
    if not re.fullmatch(pattern, text):
        raise ValueError(f"{field} requires exactly {fmt.width // 4} hexadecimal digits")
    return int(text, 16)


def parse_mode(text):
    if text in ("0", "1", "2", "3", "4"):
        return MODES[int(text)]
    text = text.upper()
    if text not in MODES:
        raise ValueError("frm must be 0..4 or RNE/RTZ/RDN/RUP/RMM")
    return text


def groups(reader, expected, modes=MODES):
    """Stream groups; reject gaps, duplicate IDs, missing/reopened blocks.

    ``modes`` is the exact frm set expected per sample; the legacy observation
    mode uses all five, the RNE truth gate uses only ("RNE",).
    """
    header = tuple(reader.fieldnames or ())
    if header not in (FIELDS, FIELDS + ("rne_ref_ulp",)):
        raise ValueError("CSV header must be " + ",".join(FIELDS) + " and optional rne_ref_ulp")
    seen_ids, closed_scopes = set(), set()
    current, scope, rows, corpus_count = None, None, {}, 0

    def check_block(block, count):
        if count != expected[block]:
            raise ValueError(f"scope {block}: expected {expected[block]} corpus IDs, got {count}")

    for lineno, row in enumerate(reader, 2):
        if None in row or any(row[k] is None for k in header):
            raise ValueError(f"line {lineno}: wrong field count")
        if "rne_ref_ulp" in row and row["rne_ref_ulp"] and not re.fullmatch(r"[0-9]+", row["rne_ref_ulp"]):
            raise ValueError(f"line {lineno}: rne_ref_ulp must be blank or an unsigned decimal integer")
        function = row["function"]
        if function not in ALL_FUNCTIONS or row["interface"] not in ("Nx", "array") or row["lmul"] not in ("1", "2") or not row["sample_id"]:
            raise ValueError(f"line {lineno}: invalid function/interface/lmul/sample_id")
        key = (function, row["interface"], row["lmul"], row["sample_id"])
        if key[:3] not in expected:
            raise ValueError(f"line {lineno}: unexpected scope {key[:3]}")
        sample = key[3]
        if re.fullmatch(r"C(?:0|[1-9][0-9]*)", sample):
            if int(sample[1:]) >= expected[key[:3]]:
                raise ValueError(f"group {key}: corpus ID out of range")
        elif not re.fullmatch(r"S(?:0|[1-9][0-9]*):(?:0|[1-9][0-9]*)", sample):
            raise ValueError(f"group {key}: invalid sample_id")
        if current is not None and key != current:
            if set(rows) != set(modes):
                raise ValueError(f"group {current}: missing frm records")
            yield current, rows
            seen_ids.add(current[3])
            corpus_count += current[3].startswith("C")
            rows = {}
        next_scope = key[:3]
        if next_scope != scope:
            if scope is not None:
                check_block(scope, corpus_count)
                closed_scopes.add(scope)
                seen_ids.clear()
                corpus_count = 0
            if next_scope in closed_scopes:
                raise ValueError(f"scope {next_scope}: block repeated after closure")
            scope = next_scope
        if key != current and key[3] in seen_ids:
            raise ValueError(f"group {key}: duplicate or non-contiguous sample_id")
        current = key
        fmt = B32 if function in ("logf", "expf") else B64
        try:
            x = parse_bits(row["x_bits"], fmt, "x_bits")
            z = parse_bits(row["z_bits"], fmt, "z_bits", optional=function not in BINARY)
            if function not in BINARY and z is not None:
                raise ValueError("unary z_bits must be empty")
            y = parse_bits(row["y_bits"], fmt, "y_bits")
            ref = parse_bits(row["ref_bits"], fmt, "ref_bits", optional=True)
            if sample.startswith("C") and ref is None:
                raise ValueError("corpus rows require ref_bits")
            if sample.startswith("S") and ref is not None:
                raise ValueError("semantic rows must not claim a frozen reference")
            mode = parse_mode(row["frm"])
        except ValueError as exc:
            raise ValueError(f"line {lineno}: {exc}") from exc
        if mode not in modes:
            raise ValueError(f"line {lineno}: frm {mode} is not expected in this run")
        if mode in rows:
            raise ValueError(f"group {key}: duplicate frm {mode}")
        if rows and (x, z, ref) != next(iter(rows.values()))[:3]:
            raise ValueError(f"group {key}: input or reference differs across frm")
        rows[mode] = (x, z, ref, y)
    if current is None:
        raise ValueError("empty input: no sample groups")
    if set(rows) != set(modes):
        raise ValueError(f"group {current}: missing frm records")
    yield current, rows
    corpus_count += current[3].startswith("C")
    check_block(scope, corpus_count)
    closed_scopes.add(scope)
    if closed_scopes != set(expected):
        missing = sorted(set(expected) - closed_scopes)
        raise ValueError(f"missing expected scopes: {missing}")


def analyze_group(mpfr, key, rows, precisions):
    function = key[0]
    fmt = B32 if function in ("logf", "expf") else B64
    x, z, ref, _ = rows["RNE"]
    inputs = (x, z) if function in BINARY else (x,)
    kinds = [ieee_kind(b, fmt) for b in inputs]
    if "nan" in kinds:
        return "input_nan", "unresolved", {mode: "unresolved" for mode in MODES}, {mode: "unresolved" for mode in MODES}, 0
    if "inf" in kinds:
        return "input_inf", "unresolved", {mode: "unresolved" for mode in MODES}, {mode: "unresolved" for mode in MODES}, 0
    last = None
    for precision in precisions:
        bounds, signs, status = mpfr.bounds(function, x, z, fmt, precision)
        if status != "ok":
            return status, "unresolved", {mode: "unresolved" for mode in MODES}, {mode: "unresolved" for mode in MODES}, precision
        category = target_class(bounds, fmt)
        refstatus = reference_status(bounds, signs, fmt, ref)
        compared, errors = {}, {}
        baseline = rows["RNE"][3]
        baseline_kind = ieee_kind(baseline, fmt)
        finite_kinds = ("normal", "subnormal", "zero")
        numerical_categories = NUMERICAL_CATEGORIES
        for mode in MODES:
            got = rows[mode][3]
            kind = ieee_kind(got, fmt)
            if category not in numerical_categories or baseline_kind not in finite_kinds or kind not in finite_kinds:
                compared[mode] = "unresolved"
            else:
                compared[mode] = compare_closeness(ieee_fraction(got, fmt), ieee_fraction(baseline, fmt), bounds)
            if category in numerical_categories and kind in finite_kinds:
                errors[mode] = ulp_error_bin(ieee_fraction(got, fmt), bounds, fmt)
            else:
                errors[mode] = "unresolved"
        last = (category, refstatus, compared, errors, precision)
        refinable = category.startswith("cross_") or refstatus in ("unresolved", "zero_sign_unresolved")
        if category in numerical_categories and (any(v == "unresolved" for v in compared.values()) or any(v in ("unresolved", "cross_binade") for v in errors.values())):
            refinable = True
        if not refinable:
            break
    return last


def load_oracles(directory, profile, functions):
    """Load only explicitly supplied frozen headers, verifying their SHA."""
    result, cache = {}, {}
    for function in functions:
        if profile == "unit":
            name, count, digest, xname, zname, rname = UNIT[function]
        else:
            if function not in PERF_HASH:
                raise ValueError(f"profile perf has no pinned frozen header for {function}")
            name, count, digest = function + ".h", 1024, PERF_HASH[function]
            xname, zname, rname = "input_bits", ("second_bits" if function in BINARY else None), "reference_bits"
        path = Path(directory) / name
        if path not in cache:
            raw = path.read_bytes()
            actual = hashlib.sha256(raw).hexdigest()
            if actual != digest:
                raise ValueError(f"frozen header SHA mismatch: {path}; got {actual}")
            text = raw.decode("ascii")
            arrays = {}
            pattern = r"static const uint(?:32|64)_t\s+(\w+)\[[^\]]+\]\s*=\s*\{(.*?)\};"
            for match in re.finditer(pattern, text, re.S):
                arrays[match[1]] = [int(value, 16) for value in re.findall(r"0x([0-9a-fA-F]+)", match[2])]
            cache[path] = arrays
            print(f"# oracle={path} sha256={actual}", file=sys.stderr)
        arrays = cache[path]
        names = (xname, zname, rname)
        try:
            loaded = tuple(arrays[n] if n is not None else None for n in names)
        except KeyError as exc:
            raise ValueError(f"frozen header missing array {exc}") from exc
        if any(values is not None and len(values) != count for values in loaded):
            raise ValueError(f"frozen header array count mismatch for {function}")
        result[function] = loaded
    return result


def parse_selection(text, allowed, label):
    values = text.split(",")
    if not values or len(set(values)) != len(values) or any(value not in allowed for value in values):
        raise ValueError(f"invalid {label}; allowed: {','.join(allowed)}")
    return tuple(values)


def digest_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def write_reference_failure(stream, key, row, status):
    """Stream one complete, CSV-escaped corpus reference failure to stderr."""
    if status not in ("mismatch", "zero_sign_mismatch"):
        raise ValueError("invalid reference mismatch status")
    function, interface, lmul, sample_id = key
    x, z, reference, _ = row
    fmt = B32 if function in ("logf", "expf") else B64
    width = fmt.width // 4
    def bits(value):
        return "" if value is None else f"0x{value:0{width}x}"
    csv.writer(stream, lineterminator="\n").writerow((
        "REFERENCE_MISMATCH", function, interface, lmul, sample_id,
        status, bits(x), bits(z), bits(reference)))

# ---------------------------------------------------------------------------
# Strict sinf/f32 dual-threshold gate (--sinf-gate).  Ported from the G1a
# Phase1 implementation frozen in task 20261119-190806-sinf-dsh-workflow;
# only the module layout changed.  This path shares the exact IEEE/MPFR
# primitives above and leaves the legacy bin-analysis path untouched for
# callers that do not pass --sinf-gate.
# ---------------------------------------------------------------------------
# Strict sinf/f32 dual-threshold gate (G1a Phase 1).  This path deliberately
# shares only the exact IEEE/MPFR primitives above.  The seven-function
# historical bin-analysis path below is unchanged and remains reachable
# without --sinf-gate.
SINF_MANIFEST_FIELDS = ("sample_id", "function", "interface", "lmul",
                        "x_bits", "status", "expected_kind")
SINF_COMPLETE_KEYS = ("pilot_plan_sha256", "lanes_sha256", "coverage_sha256",
                      "groups_sha256", "states_sha256", "identity_sha256",
                      "observer_sha256", "environment_sha256", "run_role",
                      "functions", "gate_status", "instr_count", "instr_cap")
SINF_INSTR_CAP = 100_000_000
SINF_THRESHOLDS = (Fraction(1), Fraction(7, 2))
HEX64 = re.compile(r"[0-9a-f]{64}")
# G2 cell collection appends mask identity to the lane ledger. The legacy
# 9/10-column ledger (Phase1 fixtures) stays valid and is treated as the
# Nx/1/unmasked cell.
SINF_MASK_FIELDS = ("mask", "mask_mode", "lane_active")
SINF_LANE_HEADERS = (FIELDS, FIELDS + ("rne_ref_ulp",),
                     FIELDS + SINF_MASK_FIELDS,
                     FIELDS + ("rne_ref_ulp",) + SINF_MASK_FIELDS)
SINF_INTERFACE_TEXT = ("Nx", "array")
SINF_LMULS = (1, 2, 4, 8)


def parse_sinf_cell(text):
    """Parse a judged cell: variable-m2-masked / fixed-m8-unmasked / Nx-1-unmasked."""
    match = re.fullmatch(r"([A-Za-z]+)[-/]m?([0-9]+)[-/](unmasked|masked)", text)
    if not match:
        raise ValueError(f"cell must look like variable-m2-masked: {text!r}")
    iface = {"variable": 0, "Nx": 0, "fixed": 1, "array": 1}.get(match[1])
    if iface is None:
        raise ValueError(f"cell interface must be variable/Nx/fixed/array: {text!r}")
    lmul = int(match[2])
    if lmul not in SINF_LMULS:
        raise ValueError(f"cell LMUL must be 1/2/4/8: {text!r}")
    return (SINF_INTERFACE_TEXT[iface], lmul, match[3])


SINF_CELL_LEGACY = ("Nx", 1, "unmasked")


def _sinf_spacing(value, fmt):
    """S(t): normal binade spacing, or the minimum subnormal elsewhere."""
    if value == 0 or value < fmt.minnormal:
        return fmt.minsubnormal
    return power2(floor_log2_fraction(value) - fmt.frac)


def _sinf_metrics(bounds, got, fmt):
    """Exact true-ULP L/U over an MPFR-enclosed truth interval.

    S_min/S_max are taken over the closed truth interval.  For an interval
    crossing zero S_min is the subnormal quantum; this is conservative and
    never invents a smaller error than the interval justifies.
    """
    lo, hi = bounds
    if lo > hi:
        raise RuntimeError("sinf truth interval is inverted")
    if lo <= 0 <= hi:
        s_min = fmt.minsubnormal
        s_max = max(_sinf_spacing(abs(lo), fmt), _sinf_spacing(abs(hi), fmt))
    else:
        a, b = (lo, hi) if lo > 0 else (-hi, -lo)
        s_min, s_max = _sinf_spacing(a, fmt), _sinf_spacing(b, fmt)
    g = ieee_fraction(got, fmt)
    if lo <= g <= hi:
        d_min = Fraction(0)
    else:
        d_min = min(abs(g - lo), abs(g - hi))
    d_max = max(abs(g - lo), abs(g - hi))
    return d_min / s_max, d_max / s_min


def sinf_reference(bounds, signs, fmt=B32):
    """Return a traceable RNE reference only when both directed endpoints agree.

    This is intentionally separate from true-ULP judging.  A reference is
    never invented: if RNDD/RNDU endpoints round to different target bits (or
    only differ in signed zero), the caller records unresolved, not zero.
    """
    lo, hi = bounds
    left = round_rne_bits(lo, fmt, signs[0])
    right = round_rne_bits(hi, fmt, signs[1])
    if left != right:
        if left & ~fmt.sign == 0 and right & ~fmt.sign == 0:
            return None, "zero_sign_unresolved"
        return None, "unresolved"
    return left, "ok"


def _sinf_verdict(lower, upper, threshold):
    if upper <= threshold:
        return "pass"
    if lower > threshold:
        return "fail"
    return "unresolved"


def _truth_sign(bounds):
    """Sign of a nonzero truth interval; None if it is not yet determined."""
    lo, hi = bounds
    if lo > 0:
        return 1
    if lo < 0 and hi < 0:
        return -1
    if lo == 0 and hi == 0:
        return 0
    return None


def _sinf_gate_verdict(numeric, semantic):
    """Combine independent numeric and semantic outcomes for one threshold."""
    if semantic == "fail" or numeric == "fail":
        return "fail"
    if semantic == "unresolved" or numeric == "unresolved":
        return "unresolved"
    return "pass"


def sinf_certify(mpfr, x_bits, y_bits, precisions=(512, 1024, 2048)):
    """Judge one sinf/f32 output at both true-ULP thresholds.

    Numeric bounds/verdicts, semantic sign/class status, and the per-threshold
    combined gate are kept separate.  fflags/errno are NOT read or gated here;
    they belong to the separate collector/state evidence.  A numeric pass never
    turns an unproven sign or a semantic failure into a pass.
    """
    fmt = B32
    xkind = ieee_kind(x_bits, fmt)
    ykind = ieee_kind(y_bits, fmt)
    result = {"x_bits": x_bits, "y_bits": y_bits, "expected_kind": xkind,
              "lower": None, "upper": None, "precision": 0,
              "numeric_verdict_1_0": "unresolved",
              "numeric_verdict_3_5": "unresolved",
              "semantic_status": "unresolved", "semantic_reason": "",
              "verdict_1_0": "unresolved", "verdict_3_5": "unresolved",
              "semantic_ok": False, "reason": ""}

    def finish(numeric10, numeric35, semantic, semantic_reason, numeric_reason=""):
        result.update(numeric_verdict_1_0=numeric10, numeric_verdict_3_5=numeric35,
                      semantic_status=semantic, semantic_reason=semantic_reason,
                      semantic_ok=(semantic == "pass"),
                      verdict_1_0=_sinf_gate_verdict(numeric10, semantic),
                      verdict_3_5=_sinf_gate_verdict(numeric35, semantic),
                      reason=semantic_reason or numeric_reason or "ok")
        return result

    if xkind == "nan" or xkind == "inf":
        quiet = ykind == "nan" and bool(y_bits & (1 << (fmt.frac - 1)))
        reason = ("nan_expected_qnan" if xkind == "nan" else "inf_expected_qnan") if quiet else (
            "nan_output_not_qnan" if xkind == "nan" else "inf_output_not_qnan")
        return finish("n/a", "n/a", "pass" if quiet else "fail", reason)

    if xkind == "zero":
        if ykind == "zero":
            sign_ok = bool(x_bits & fmt.sign) == bool(y_bits & fmt.sign)
            return finish("pass", "pass", "pass" if sign_ok else "fail",
                          "zero_exact" if sign_ok else "zero_sign_mismatch")
        if ykind in ("normal", "subnormal"):
            # Exact zero input with a finite nonzero output: true error is
            # |y|/2^-149, not a fabricated zero certificate.
            error = abs(ieee_fraction(y_bits, fmt)) / fmt.minsubnormal
            numeric10 = _sinf_verdict(error, error, SINF_THRESHOLDS[0])
            numeric35 = _sinf_verdict(error, error, SINF_THRESHOLDS[1])
            result.update(lower=error, upper=error, precision=0)
            return finish(numeric10, numeric35, "fail", "zero_input_nonzero_output")
        # Non-finite output from exact zero has no finite error bound.
        result.update(lower=None, upper=None, precision=0)
        return finish("unresolved", "unresolved", "fail", "zero_input_nonfinite_output")

    if ykind not in ("normal", "subnormal", "zero"):
        result.update(lower=None, upper=None, precision=0)
        return finish("fail", "fail", "fail", "finite_truth_nonfinite_output")

    last = None
    for precision in precisions:
        bounds, _signs, status = mpfr.bounds("sin", x_bits, None, fmt, precision)
        if status != "ok":
            last = (None, None, precision, "unresolved", "unresolved",
                    "unresolved", status, status)
            continue
        try:
            lower, upper = _sinf_metrics(bounds, y_bits, fmt)
        except ValueError as exc:
            last = (None, None, precision, "unresolved", "unresolved",
                    "unresolved", str(exc), str(exc))
            continue
        numeric10 = _sinf_verdict(lower, upper, SINF_THRESHOLDS[0])
        numeric35 = _sinf_verdict(lower, upper, SINF_THRESHOLDS[1])
        semantic, semantic_reason = "pass", ""
        if ykind == "zero":
            sign = _truth_sign(bounds)
            if sign is None:
                semantic, semantic_reason = "unresolved", "truth_sign_unresolved"
            elif sign == 0:
                semantic, semantic_reason = "unresolved", "truth_sign_zero_unresolved"
            elif sign != (-1 if bool(y_bits & fmt.sign) else 1):
                semantic, semantic_reason = "fail", "zero_sign_mismatch"
        last = (lower, upper, precision, numeric10, numeric35,
                semantic, semantic_reason, "")
        if (numeric10 != "unresolved" and numeric35 != "unresolved"
                and semantic != "unresolved"):
            break
    lower, upper, precision, numeric10, numeric35, semantic, semantic_reason, numeric_reason = last
    result.update(lower=lower, upper=upper, precision=precision)
    return finish(numeric10, numeric35, semantic, semantic_reason, numeric_reason)

def _sinf_load_csv(path):
    path = Path(path)
    opener = gzip.open if path.suffix == ".gz" else open
    with opener(path, "rt", newline="", encoding="utf-8") as stream:
        reader = csv.DictReader(stream)
        rows = list(reader)
        return rows, tuple(reader.fieldnames or ())


def load_sinf_manifest(path):
    rows, header = _sinf_load_csv(path)
    missing = [name for name in SINF_MANIFEST_FIELDS if name not in header]
    if missing:
        raise ValueError("sinf manifest missing columns: " + ",".join(missing))
    if not rows:
        raise ValueError("sinf manifest is empty")
    seen, required, benign = set(), [], []
    for row in rows:
        sample = row["sample_id"]
        if not sample or sample in seen:
            raise ValueError("sinf manifest: blank or duplicate sample_id")
        seen.add(sample)
        if (row["function"] != "sinf" or row["interface"] not in ("Nx", "any")
                or row["lmul"] not in ("1", "any")):
            raise ValueError(f"sinf manifest {sample}: expected sinf/Nx/1 (or any for a multi-cell corpus)")
        try:
            x = parse_bits(row["x_bits"], B32, "x_bits")
        except ValueError as exc:
            raise ValueError(f"sinf manifest {sample}: {exc}") from exc
        kind = ieee_kind(x, B32)
        expected = row["expected_kind"]
        if expected not in ("finite", "zero", "subnormal", "inf", "nan"):
            raise ValueError(f"sinf manifest {sample}: invalid expected_kind")
        actual_kind = "nan" if kind == "nan" else kind
        if expected == "finite" and actual_kind != "normal":
            raise ValueError(f"sinf manifest {sample}: expected finite but x is {actual_kind}")
        if expected in ("zero", "subnormal", "inf") and actual_kind != expected:
            raise ValueError(f"sinf manifest {sample}: expected {expected} but x is {actual_kind}")
        if expected == "nan" and actual_kind != "nan":
            raise ValueError(f"sinf manifest {sample}: expected nan but x is {actual_kind}")
        status = row["status"]
        if status not in ("required", "observation"):
            raise ValueError(f"sinf manifest {sample}: invalid status")
        if status != "required":
            raise ValueError(f"sinf manifest {sample}: Phase1 required rows only")
        class_ = row.get("class", "")
        if class_ == "benign_fill":
            benign.append(sample)
        else:
            # G2 corpus bundles declare their own segment names
            # (boundary_block/edge/random_train/watch/...); the Phase1 quota
            # below still applies whenever the pilot classes are in use.
            required.append(dict(row, x_bits=f"{x:08x}", expected_kind=expected,
                                 class_=class_))
    classes = collections.Counter(row["class_"] for row in required if row["class_"])
    pilot = any(classes.get(name) for name in ("finite_hot", "finite_cold", "special"))
    if pilot and (classes.get("finite_hot", 0) + classes.get("finite_cold", 0) != 128 or
                  classes.get("special", 0) != 28 or len(benign) != 16):
        raise ValueError("sinf manifest: expected 96+32 finite, 28 special, 16 benign")
    return required


def load_sinf_lanes(path, manifest, cell=None):
    """Load the judged cell's lanes and keep the mask evidence apart.

    Numeric judgement uses the all-active/unmasked rows only: mask_mode
    `alternating` rows are exception/derived evidence, `all_zero` captures emit
    no lane rows.  frm consistency is defined over lane_active==1 rows only --
    inactive-lane outputs are architecturally unspecified and may differ across
    frm, so including them would turn every masked cell into a false state_fail.
    """
    rows, header = _sinf_load_csv(path)
    if header not in SINF_LANE_HEADERS:
        raise ValueError("sinf lanes header must be " + ",".join(FIELDS)
                         + " (+ optional rne_ref_ulp / mask,mask_mode,lane_active)")
    extended = "mask" in header
    wanted_cell = SINF_CELL_LEGACY if cell is None else cell
    gate = collections.defaultdict(dict)
    evidence = collections.defaultdict(list)
    by_sample = {row["sample_id"] for row in manifest}
    for lineno, row in enumerate(rows, 2):
        if row["function"] != "sinf":
            raise ValueError(f"sinf lanes line {lineno}: expected function sinf")
        if row["z_bits"] != "" or row["ref_bits"] != "" or row.get("rne_ref_ulp", "") != "":
            raise ValueError(f"sinf lanes line {lineno}: z/ref/rne_ref_ulp must be empty")
        mask = (row.get("mask", "") or "unmasked") if extended else "unmasked"
        mode = (row.get("mask_mode", "") or "") if extended else ""
        active = (row.get("lane_active", "") or "1") if extended else "1"
        if active not in ("0", "1"):
            raise ValueError(f"sinf lanes line {lineno}: lane_active must be 0 or 1")
        if mode == "":
            mode = "unmasked" if mask == "unmasked" else "all_active"
        if mode not in ("unmasked", "all_active", "alternating", "all_zero"):
            raise ValueError(f"sinf lanes line {lineno}: unknown mask_mode {mode!r}")
        try:
            lmul = int(row["lmul"])
        except ValueError:
            raise ValueError(f"sinf lanes line {lineno}: lmul is not an integer") from None
        this_cell = (row["interface"], lmul, mask)
        if this_cell != wanted_cell:
            continue
        if cell is None and (row["interface"] != "Nx" or row["lmul"] != "1"):
            raise ValueError("sinf lanes legacy run must be Nx/1")
        sample = row["sample_id"]
        try:
            frm = parse_mode(row["frm"])
            x = parse_bits(row["x_bits"], B32, "x_bits")
            y = parse_bits(row["y_bits"], B32, "y_bits")
        except ValueError as exc:
            raise ValueError(f"sinf lanes line {lineno}: {exc}") from exc
        if mode in ("alternating", "all_zero"):
            evidence[mode].append((sample, frm, x, y, active))
            continue
        if active == "0":
            # Inactive-lane record: kept out of the numeric gate entirely.
            evidence["inactive_gate"].append((sample, frm, x, y, active))
            continue
        if sample not in by_sample:
            raise ValueError(f"sinf lanes line {lineno}: unknown sample_id {sample}")
        if frm in gate[sample]:
            raise ValueError(f"sinf lanes: duplicate ({sample},{frm})")
        gate[sample][frm] = (x, y)
    if wanted_cell[2] == "masked":
        alternating = evidence.get("alternating", [])
        active = sum(1 for row in alternating if row[4] == "1")
        inactive = sum(1 for row in alternating if row[4] == "0")
        if not alternating:
            raise ValueError("sinf masked cell has no alternating-mask evidence rows")
        if active == 0 or inactive == 0:
            raise ValueError("sinf masked cell alternating evidence must contain active and inactive lanes")
    wanted = {(r["sample_id"], mode) for r in manifest for mode in MODES}
    got = {(sample, mode) for sample, modes in gate.items() for mode in modes}
    if got != wanted:
        missing = sorted(wanted - got)[:3]
        extra = sorted(got - wanted)[:3]
        raise ValueError(f"sinf lanes coverage mismatch; missing={missing} extra={extra}")
    for sample, modes in gate.items():
        if set(modes) != set(MODES):
            raise ValueError(f"sinf lanes {sample}: missing frm records")
        x = next(iter(modes.values()))[0]
        if any(value[0] != x for value in modes.values()):
            raise ValueError(f"sinf lanes {sample}: x_bits differs across frm")
    return gate, evidence


def _sinf_plan_digest(manifest_path):
    directory = Path(manifest_path).resolve().parent
    names = ("README.md", "p1-run-params.csv", "p1-samples.csv")
    hashes = {}
    for name in names:
        target = directory / name
        if not target.is_file():
            raise ValueError(f"sinf plan file missing: {target}")
        hashes[name] = digest_file(target)
    text = "".join(f"{name},{hashes[name]}\n" for name in sorted(names))
    return hashlib.sha256(text.encode("ascii")).hexdigest(), hashes


def _strict_count(text, name):
    cleaned = text.replace(",", "").strip()
    if not re.fullmatch(r"[0-9]+", cleaned):
        raise ValueError(f"sinf COMPLETE {name} is not a decimal count")
    value = int(cleaned)
    if value <= 0:
        raise ValueError(f"sinf COMPLETE {name} must be positive")
    return value


def _sinf_sibling(sibling_dir, *names):
    directory = Path(sibling_dir)
    for name in names:
        candidate = directory / name
        if candidate.is_file():
            return candidate
    raise ValueError("sinf judge missing sibling file: " + ",".join(names))


def load_sinf_complete(path, manifest_path, lane_sha, run_identity, code_sha,
                       sibling_dir=None, cell=None):
    rows, header = _sinf_load_csv(path)
    if header != ("role", "value"):
        raise ValueError("sinf COMPLETE header must be role,value")
    values = {}
    for row in rows:
        role, value = row["role"], row["value"]
        if role in values:
            raise ValueError(f"sinf COMPLETE duplicate role {role}")
        values[role] = value
    missing = [key for key in SINF_COMPLETE_KEYS if key not in values]
    if missing:
        raise ValueError("sinf COMPLETE missing roles: " + ",".join(missing))
    if values["functions"] != "sinf":
        raise ValueError("sinf COMPLETE functions must be sinf")
    if values["gate_status"] != "pass":
        raise ValueError("sinf COMPLETE gate_status is not pass")
    if values["run_role"] != "baseline":
        raise ValueError("sinf COMPLETE run_role is not baseline")
    for role in ("pilot_plan_sha256", "lanes_sha256", "identity_sha256",
                 "coverage_sha256", "groups_sha256", "states_sha256",
                 "observer_sha256", "environment_sha256"):
        if not HEX64.fullmatch(values[role]):
            raise ValueError(f"sinf COMPLETE {role} is not a 64-hex digest")
    instr_count = _strict_count(values["instr_count"], "instr_count")
    instr_cap = _strict_count(values["instr_cap"], "instr_cap")
    if instr_cap > SINF_INSTR_CAP:
        raise ValueError("sinf COMPLETE instr_cap exceeds 100M")
    if instr_count >= instr_cap:
        raise ValueError("sinf COMPLETE instr_count is not below instr_cap")
    if values["lanes_sha256"] != lane_sha:
        raise ValueError("sinf COMPLETE lanes_sha256 does not match --lane-sha256")
    if values["identity_sha256"] != run_identity:
        raise ValueError("sinf COMPLETE identity_sha256 does not match --run-identity")
    plan, _ = _sinf_plan_digest(manifest_path)
    if values["pilot_plan_sha256"] != plan:
        raise ValueError("sinf COMPLETE pilot_plan_sha256 does not match manifest bundle")
    directory = Path(sibling_dir) if sibling_dir is not None else Path(path).resolve().parent
    for role, names in (("coverage_sha256", ("coverage.csv",)),
                        ("groups_sha256", ("groups.csv.gz", "groups.csv")),
                        ("states_sha256", ("states.csv",))):
        sibling = _sinf_sibling(directory, *names)
        if digest_file(sibling) != values[role]:
            raise ValueError(f"sinf COMPLETE {role} does not match {sibling}")
    coverage_path = _sinf_sibling(directory, "coverage.csv")
    coverage, coverage_header = _sinf_load_csv(coverage_path)
    required_columns = ("function", "interface", "lmul", "expected_lanes",
                        "observed_lanes", "status")
    if any(name not in coverage_header for name in required_columns):
        raise ValueError("sinf coverage.csv missing required columns")
    # Coverage is per (cell, corpus segment). The judged cell is the only one
    # that may contribute rows; every segment row must be complete and the
    # totals must match, so a partially covered corpus cannot be signed off.
    wanted_cell = SINF_CELL_LEGACY if cell is None else cell
    matching = []
    for row in coverage:
        if row["function"] != "sinf" or row["interface"] != wanted_cell[0]:
            continue
        try:
            lmul = int(row["lmul"])
        except ValueError:
            raise ValueError("sinf coverage lmul is not an integer") from None
        if lmul != wanted_cell[1]:
            continue
        mask = (row.get("mask", "") or "unmasked") if "mask" in coverage_header else "unmasked"
        if mask != wanted_cell[2]:
            continue
        matching.append(row)
    cell_name = f"{wanted_cell[0]}/m{wanted_cell[1]}/{wanted_cell[2]}"
    if not matching:
        raise ValueError(f"sinf coverage.csv has no {cell_name} row")
    for row in matching:
        if row["status"] != "complete":
            raise ValueError(f"sinf coverage status is not complete ({cell_name}/{row.get('segment','all')})")
    def lane_total(name):
        # Per-segment rows may legitimately carry zero lanes (a mask-only or
        # semantic-only segment); counts must still be plain decimals.
        value = 0
        for row in matching:
            cleaned = (row[name] or "").replace(",", "").strip()
            if not re.fullmatch(r"[0-9]+", cleaned):
                raise ValueError(f"sinf coverage {name} is not a decimal count")
            value += int(cleaned)
        return value
    expected_lanes = lane_total("expected_lanes")
    observed_lanes = lane_total("observed_lanes")
    if expected_lanes != observed_lanes:
        raise ValueError("sinf coverage missing lanes")
    if "expected_calls" in coverage_header:
        expected_calls = lane_total("expected_calls")
        observed_calls = lane_total("observed_calls")
        if expected_calls != observed_calls:
            raise ValueError("sinf coverage call counts differ")
    values["cell"] = cell_name
    values["coverage_segments"] = len(matching)
    values["identity_adjudication"] = "not_adjudicated"
    values["instr_count_parsed"] = str(instr_count)
    values["instr_cap_parsed"] = str(instr_cap)
    return values

def sinf_gate(manifest, lanes, complete, lane_sha, run_identity, mpfr,
              precisions=(512, 1024, 2048), cell=None, evidence=None):
    """Validate pre-registration/identity and return per-sample strict rows.

    Numeric, semantic and per-threshold combined outcomes remain separate.
    A numeric failure at T=1.0 never erases a T=3.5 numeric result, and a
    numeric unresolved is not reported as a semantic failure.
    """
    if not HEX64.fullmatch(lane_sha):
        raise ValueError("lane_sha256 must be exactly 64 lowercase hex")
    if not HEX64.fullmatch(run_identity):
        raise ValueError("run_identity must be exactly 64 lowercase hex")
    wanted_cell = SINF_CELL_LEGACY if cell is None else cell
    alternating = (evidence or {}).get("alternating", []) if wanted_cell[2] == "masked" else []
    required = {r["sample_id"]: r for r in manifest
                if r.get("class_", r.get("class", "")) != "benign_fill"}
    missing = sorted(set(required) - set(lanes))
    extra = sorted(set(lanes) - set(required))
    if missing or extra:
        raise ValueError(f"sinf manifest/lane key mismatch: missing={missing[:3]} extra={extra[:3]}")
    rows, counts = [], collections.Counter()
    for sample in sorted(required):
        modes = lanes[sample]
        x_bits = modes[MODES[0]][0]
        if x_bits != int(required[sample]["x_bits"], 16):
            raise ValueError(f"sinf manifest/lane x_bits mismatch for {sample}")
        y_bits = [modes[mode][1] for mode in MODES]
        # frm consistency only over lane_active==1 rows: load_sinf_lanes already
        # drops lane_active==0 rows from `modes`, so inactive outputs can never
        # turn a masked cell into a false state_fail.
        frm_ok = len(set(y_bits)) == 1
        # Mask channel cross-check: an alternating-mask active lane must have
        # produced exactly the all-active output for its input lane. A mismatch
        # means the packed-mask bit order or lane mapping is wrong.
        mask_ok = True
        for ev_sample, ev_frm, ev_x, ev_y, ev_active in alternating:
            if ev_sample != sample or ev_active != "1":
                continue
            if ev_frm in modes and (modes[ev_frm][1] != ev_y or modes[ev_frm][0] != ev_x):
                mask_ok = False
                counts["mask_active_mismatch"] += 1
                break
        judged = sinf_certify(mpfr, x_bits, y_bits[0], precisions)
        numeric10 = judged["numeric_verdict_1_0"]
        numeric35 = judged["numeric_verdict_3_5"]
        semantic = judged["semantic_status"]
        gate10 = judged["verdict_1_0"]
        gate35 = judged["verdict_3_5"]
        state_ok = frm_ok and mask_ok
        if not state_ok:
            gate10 = gate35 = "fail"
            counts["state_fail"] += 1
        rows.append({"sample_id": sample, "class": required[sample].get("class_", ""),
                     "expected_kind": required[sample]["expected_kind"],
                     "x_bits": f"{x_bits:08x}", "y_bits": f"{y_bits[0]:08x}",
                     "lower": "" if judged["lower"] is None else str(judged["lower"]),
                     "upper": "" if judged["upper"] is None else str(judged["upper"]),
                     "numeric_1_0": numeric10, "numeric_3_5": numeric35,
                     "semantic_status": semantic,
                     "semantic_reason": judged["semantic_reason"],
                     "verdict_1_0": gate10, "verdict_3_5": gate35,
                     "state_ok": state_ok,
                     "precision": judged["precision"],
                     "semantic_ok": semantic == "pass",
                     "reason": judged["reason"]})
        counts["samples"] += 1
        for threshold, verdict, numeric in (("u10", gate10, numeric10),
                                            ("u35", gate35, numeric35)):
            counts[threshold + "_" + verdict] += 1
            counts["numeric_" + threshold + "_" + numeric] += 1
        counts["semantic_" + semantic] += 1
        if gate10 == "pass" and gate35 == "pass":
            if semantic == "pass" and state_ok:
                counts["overall_pass"] += 1
            else:
                counts["overall_unresolved"] += 1
        elif "fail" in (gate10, gate35):
            counts["overall_fail"] += 1
        else:
            counts["overall_unresolved"] += 1
    return rows, counts

@dataclass(frozen=True)
class Certification:
    """One RNE truth verdict with exact Fraction bounds for the worst case."""
    verdict: str                 # "pass" | "fail" | "unresolved"
    category: str
    upper: object = None         # exact Fraction |value - truth|/spacing bound
    lower: object = None
    spacing: object = None
    expected_bits: object = None
    precision: object = None


GATE_FIELDS = ("function", "interface", "lmul", "sample_kind", "samples",
               "threshold_ulp", "pass", "fail", "unresolved", "status", "bounded_ulp_lanes",
               "frozen_ref_equal", "worst_sample_id", "worst_verdict",
               "worst_category", "worst_upper_ulp", "worst_x_bits",
               "worst_z_bits", "worst_got_bits")


def gate_corpus_index(sample_index, total, samples):
    """Deterministic 1G-budget subsample: C<i> -> frozen index i*total//N."""
    if not 0 < samples <= total:
        raise ValueError(f"--samples must satisfy 0 < N <= {total}, got {samples}")
    if not 0 <= sample_index < samples:
        raise ValueError(f"corpus sample index {sample_index} outside 0..{samples - 1}")
    return sample_index * total // samples


def _bits_text(value, fmt):
    return "" if value is None else f"0x{value:0{fmt.width // 4}x}"


def certify_point(mpfr, function, x, z, got, fmt, precisions, threshold):
    """Certify one RNE output against the MPFR-directed truth enclosure.

    The frozen rounded reference is never consulted: the verdict uses the real
    value interval only (plus ISO C99 special-value semantics as implemented by
    MPFR).  "pass" means the exact upper bound is <= threshold; "fail" means
    the lower bound already exceeds threshold or a non-finite/sign expectation
    is violated; "unresolved" stays fail-closed.  Equal threshold passes.
    """
    if function not in ALL_FUNCTIONS:
        return Certification("unresolved", "unsupported_function")
    threshold = Fraction(threshold)
    if threshold < 0:
        raise ValueError("threshold must be non-negative")
    got_kind = ieee_kind(got, fmt)
    got_detail = ieee_detailed_kind(got, fmt)
    # MPFR has one NaN class; do not apply pow's quiet-NaN exceptions to sNaN.
    inputs = (x, z) if function in BINARY else (x,)
    if any(ieee_detailed_kind(b, fmt) == "snan" for b in inputs):
        return Certification("pass" if got_detail == "qnan" else "fail", "snan_requires_qnan")
    last = Certification("unresolved", "no_precision")
    inf_bits = fmt.expmask << fmt.frac
    overflow_edge = power2(fmt.bias + 1) - power2(fmt.bias - fmt.frac - 1)
    for precision in precisions:
        status, lo, hi, sign = mpfr.point_bounds(function, x, z, fmt, precision)
        if status == "math_nan":
            if got_kind == "nan" and got_detail == "qnan":
                return Certification("pass", "expected_qnan", precision=precision)
            return Certification("fail", "expected_qnan_got_" + got_detail, precision=precision)
        if status == "math_inf" or status == "target_overflow" or (
                status == "ok" and (lo >= overflow_edge or hi <= -overflow_edge)):
            negative = sign == -1 if status != "ok" else hi < 0
            expected = (fmt.sign if negative else 0) | inf_bits
            category = "expected_inf" if status == "math_inf" else "rne_overflow"
            verdict = "pass" if got == expected else "fail"
            return Certification(verdict, category, expected_bits=expected, precision=precision)
        if status == "math_zero":
            expected = fmt.sign if sign < 0 else 0
            if got == expected:
                return Certification("pass", "expected_zero", expected_bits=expected, precision=precision)
            return Certification("fail", "expected_zero_mismatch", expected_bits=expected, precision=precision)
        if status != "ok":
            last = Certification("unresolved", status, precision=precision)
            continue
        if lo <= -overflow_edge or hi >= overflow_edge:
            last = Certification("unresolved", "rne_overflow_boundary", precision=precision)
            continue
        if got_kind in ("nan", "inf"):
            return Certification("fail", "finite_truth_nonfinite_output", precision=precision)
        if got_kind == "zero":
            truth_sign = 1 if lo > 0 else -1 if hi < 0 else sign
            if truth_sign is None:
                last = Certification("unresolved", "zero_sign_unresolved", precision=precision)
                continue
            if (truth_sign < 0) != bool(got & fmt.sign):
                return Certification("fail", "zero_sign_mismatch", precision=precision)
        spacing, upper, lower = certify_interval(ieee_fraction(got, fmt), (lo, hi), fmt)
        if lower > threshold:
            return Certification("fail", "ulp", upper, lower, spacing, precision=precision)
        if upper <= threshold:
            return Certification("pass", "ulp", upper, lower, spacing, precision=precision)
        last = Certification("unresolved", "threshold_straddle", upper, lower, spacing, precision=precision)
    return last


def gate_analyse(reader, expected, oracles, mpfr, samples, threshold, precisions):
    """Run the RNE-only truth gate and write its summary CSV to stdout."""
    stats = {}
    expected_scopes = set(expected)

    def bucket(scope, kind):
        return stats.setdefault((scope, kind), dict(
            samples=0, pass_=0, fail=0, unresolved=0,
            frozen_equal=0, bounded=0, worst=None))

    for key, rows in groups(reader, expected, modes=("RNE",)):
        function, interface, lmul, sample_id = key
        fmt = B32 if function in ("logf", "expf") else B64
        x, z, ref, got = rows["RNE"]
        kind = "corpus_C" if sample_id.startswith("C") else "semantic_S_unvalidated"
        if kind == "corpus_C":
            total = UNIT[function][1]
            index = gate_corpus_index(int(sample_id[1:]), total, samples)
            xx, zz, rr = oracles[function]
            want = (xx[index], zz[index] if zz is not None else None, rr[index])
            if (x, z, ref) != want:
                raise ValueError(f"{key}: x/z/ref differs from frozen header")
        cert = certify_point(mpfr, function, x, z, got, fmt, precisions, threshold)
        entry = bucket(key[:3], kind)
        entry["samples"] += 1
        if cert.verdict == "pass":
            entry["pass_"] += 1
        elif cert.verdict == "fail":
            entry["fail"] += 1
        else:
            entry["unresolved"] += 1
        if kind == "corpus_C" and got == ref:
            entry["frozen_equal"] += 1
        if cert.upper is not None:
            entry["bounded"] += 1
            if entry["worst"] is None or cert.upper > entry["worst"][0]:
                entry["worst"] = (cert.upper, sample_id, cert, x, z, got)
        if cert.verdict != "pass":
            csv.writer(sys.stderr, lineterminator="\n").writerow((
                "GATE_NONPASS", function, interface, lmul, sample_id, kind,
                cert.verdict, cert.category,
                "" if cert.lower is None else str(cert.lower),
                "" if cert.upper is None else str(cert.upper),
                _bits_text(x, fmt), _bits_text(z, fmt), _bits_text(got, fmt),
                _bits_text(cert.expected_bits, fmt), cert.precision))
    actual_scopes = {key[0] for key in stats}
    if actual_scopes != expected_scopes:
        raise ValueError("coverage: missing expected scope(s): "
                         + ", ".join(map(str, sorted(expected_scopes - actual_scopes))))
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(GATE_FIELDS)
    total_fail = total_unresolved = 0
    for (scope, kind) in sorted(stats):
        entry = stats[(scope, kind)]
        status = "fail" if entry["fail"] else ("unresolved" if entry["unresolved"] else "pass")
        total_fail += entry["fail"]
        total_unresolved += entry["unresolved"]
        worst = entry["worst"]
        if worst is None:
            wid = verdict = category = upper = wx = wz = wg = ""
        else:
            _, sample_id, cert, x, z, got = worst
            fmt = B32 if scope[0] in ("logf", "expf") else B64
            wid, verdict, category = sample_id, cert.verdict, cert.category
            upper = "" if cert.upper is None else str(cert.upper)
            wx, wz, wg = _bits_text(x, fmt), _bits_text(z, fmt), _bits_text(got, fmt)
        writer.writerow((scope[0], scope[1], scope[2], kind, entry["samples"],
                         str(threshold), entry["pass_"], entry["fail"],
                         entry["unresolved"], status, entry["bounded"],
                         entry["frozen_equal"] if kind == "corpus_C" else "",
                         wid, verdict, category, upper, wx, wz, wg))
    print(f"# gate: samples={samples} max_ulp={threshold} fail={total_fail} "
          f"unresolved={total_unresolved}", file=sys.stderr)
    return 1 if (total_fail or total_unresolved) else 0



def capture_identity(manifest, path, lane_sha, functions):
    """Bind this input to an existing validated capture, not arbitrary S rows."""
    if path == "-" or Path(path).resolve() != (manifest.parent / "lanes.csv.gz").resolve():
        raise ValueError("--capture-complete requires lanes.csv.gz beside the capture manifest")
    with manifest.open(newline="", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        if reader.fieldnames != ["role", "value"]:
            raise ValueError("invalid capture completion header")
        rows = list(reader)
    info = {r["role"]: r["value"] for r in rows}
    if (len(rows) != len(info) or any(None in r or None in r.values() for r in rows)
            or info.get("lanes_sha256") != lane_sha
            or set(info.get("functions", "").split(",")) != set(functions)
            or info.get("run_role") not in ("baseline", "candidate")):
        raise ValueError("capture completion identity or function set mismatch")
    return digest_file(manifest)


def _corpus_bits(text, field, line, required=True):
    """Parse one 64-bit hexadecimal corpus field with strict fail-closed rules."""
    if text is None:
        raise ValueError(f"corpus line {line}: missing {field}")
    if text != text.strip():
        raise ValueError(f"corpus line {line}: {field} has surrounding whitespace")
    if not text:
        if required:
            raise ValueError(f"corpus line {line}: empty {field}")
        return None
    digits = text[2:] if text[:2].lower() == "0x" else text
    if not re.fullmatch(r"[0-9a-fA-F]{1,16}", digits):
        raise ValueError(f"corpus line {line}: {field} must be 1..16 hex digits")
    return int(digits, 16)


def load_frozen_corpus(path):
    """Load the historical quartet-generator CSV without inferring any data.

    The exact header is function,idx,class,y_bits,x_bits.  Rows keep CSV order
    (the generator later puts special rows first and then random rows); unknown
    functions/classes, duplicate per-function indices, malformed bit fields,
    missing atan2 operands and row-shape errors are rejected rather than
    silently skipped.
    """
    path = Path(path)
    if not path.is_file():
        raise ValueError(f"corpus CSV does not exist: {path}")
    corpus = {function: [] for function in EXTRA_FUNCTIONS}
    seen = set()
    with path.open(newline="", encoding="utf-8") as stream:
        reader = csv.DictReader(stream)
        header = tuple(reader.fieldnames or ())
        if header != CORPUS_FIELDS:
            raise ValueError("corpus header must be " + ",".join(CORPUS_FIELDS))
        for line, row in enumerate(reader, 2):
            if None in row or any(row.get(field) is None for field in CORPUS_FIELDS):
                raise ValueError(f"corpus line {line}: malformed row")
            function = row["function"]
            if function not in EXTRA_FUNCTIONS:
                raise ValueError(f"corpus line {line}: unsupported function {function!r}")
            kind = row["class"]
            if kind not in ("special", "random"):
                raise ValueError(f"corpus line {line}: class must be special or random")
            index_text = row["idx"]
            if not re.fullmatch(r"[0-9]+", index_text):
                raise ValueError(f"corpus line {line}: idx must be an unsigned decimal integer")
            index = int(index_text)
            key = (function, index)
            if key in seen:
                raise ValueError(f"corpus line {line}: duplicate idx {index} for {function}")
            seen.add(key)
            second = _corpus_bits(row["y_bits"], "y_bits", line,
                                  required=function == "atan2")
            first = _corpus_bits(row["x_bits"], "x_bits", line)
            corpus[function].append({"idx": index, "class": kind,
                                     "x": first, "y": second})
    return corpus


def select_frozen_rows(rows, count):
    """Keep every special row, then random rows in CSV order, and slice count."""
    if not isinstance(count, int) or count <= 0:
        raise ValueError("--count must be a positive integer")
    special = [row for row in rows if row["class"] == "special"]
    random = [row for row in rows if row["class"] == "random"]
    chosen = special + random
    if len(chosen) < count:
        raise ValueError(f"corpus has {len(chosen)} usable rows, need {count}")
    return chosen[:count]


def rne_point_bits(mpfr, function, first, second, fmt, precisions):
    """Return the correctly rounded RNE reference under directed MPFR bounds.

    This reuses MPFR.point_bounds() for the true-value enclosure and only
    accepts a precision where both exact endpoints round to the same IEEE
    value.  Special values are reduced to a deterministic representation
    (the historical negative qNaN for math_nan, signed infinity/zero
    otherwise); unresolved or unsupported intervals raise instead of guessing.
    """
    if function not in EXTRA_FUNCTIONS:
        raise ValueError(f"unsupported oracle function: {function}")
    precisions = tuple(precisions)
    if (not precisions or any(not isinstance(p, int) or p < 64 or p > 16384
                              for p in precisions)
            or any(left >= right for left, right in zip(precisions, precisions[1:]))):
        raise ValueError("precisions must strictly increase and each be in [64,16384]")
    # Historical quartet headers use the negative quiet NaN produced by the
    # original mpfr_get_d round-trip; NaN sign is not a mathematical contract,
    # but preserving it keeps regenerated finite/special arrays comparable.
    qnan = fmt.sign | (fmt.expmask << fmt.frac) | (1 << (fmt.frac - 1))
    infinity = fmt.expmask << fmt.frac
    last = "no precision tried"
    for precision in precisions:
        status, lo, hi, sign = mpfr.point_bounds(function, first, second, fmt, precision)
        if status == "math_nan":
            return qnan
        if status in ("math_inf", "target_overflow"):
            if sign is None:
                last = f"{status} without a signed endpoint at {precision} bits"
                continue
            return (fmt.sign if sign == -1 else 0) | infinity
        if status == "math_zero":
            if sign is None:
                last = f"math_zero without a signed endpoint at {precision} bits"
                continue
            return fmt.sign if sign < 0 else 0
        if status != "ok":
            last = f"{status} at {precision} bits"
            continue
        zero_negative = sign == -1
        left = round_rne_bits(lo, fmt, zero_negative=zero_negative)
        right = round_rne_bits(hi, fmt, zero_negative=zero_negative)
        if left == right:
            return left
        last = f"directed endpoints round differently at {precision} bits"
    raise RuntimeError(f"ambiguous RNE reference for {function} "
                       f"first={first:#x} second={second if second is None else hex(second)}: {last}")


def _header_array(values):
    parts = [f"0x{value:016x}ULL" for value in values]
    chunks = [", ".join(parts[i:i + 4]) for i in range(0, len(parts), 4)]
    return ",\n  ".join(chunks)


def render_frozen_header(function, samples, references):
    """Render the historical quartet header layout from explicit samples."""
    if len(samples) != len(references):
        raise ValueError("sample/reference count mismatch")
    binary = function == "atan2"
    lines = [f"/* Frozen MPFR-512 directed-interval oracle corpus for {function}.",
             " * Generated by gen_frozen_headers.py; do not edit by hand.",
             " * input_bits = first operand (y for atan2);"
             + (" second_bits = x;" if binary else "")
             + " reference_bits = MPFR RNE.",
             " */",
             "#include <stdint.h>",
             f"#define DATA_COUNT {len(samples)}",
             "static const uint64_t input_bits[DATA_COUNT] = {"]
    lines.append(_header_array([sample[0] for sample in samples]))
    lines[-1] += "};"
    if binary:
        lines.append("static const uint64_t second_bits[DATA_COUNT] = {")
        lines.append(_header_array([sample[1] for sample in samples]))
        lines[-1] += "};"
    lines.append("static const uint64_t reference_bits[DATA_COUNT] = {")
    lines.append(_header_array(references))
    lines[-1] += "};"
    return "\n".join(lines) + "\n"


def generate_frozen_headers(inputs, outdir, count=1024, functions=EXTRA_FUNCTIONS,
                            precisions=(512, 1024, 2048), mpfr=None):
    """Generate quartet headers from a caller-supplied frozen corpus CSV.

    All references are computed and validated before any output is written;
    an ambiguous/failed reference leaves no partially generated headers from
    this call.  Nothing is synthesized when the CSV is absent.  Return
    ``{function: (count, sha256)}`` for the caller to pin explicitly.
    """
    if isinstance(functions, str):
        functions = parse_selection(functions, EXTRA_FUNCTIONS, "functions")
    else:
        functions = tuple(functions)
    if not functions or len(set(functions)) != len(functions):
        raise ValueError("functions must be a non-empty unique selection")
    for function in functions:
        if function not in EXTRA_FUNCTIONS:
            raise ValueError(f"unsupported oracle function: {function}")
    if isinstance(precisions, str):
        precisions = tuple(int(value) for value in precisions.split(","))
    else:
        precisions = tuple(precisions)
    if (not precisions or any(not isinstance(p, int) or p < 64 or p > 16384
                              for p in precisions)
            or any(left >= right for left, right in zip(precisions, precisions[1:]))):
        raise ValueError("precisions must strictly increase and each be in [64,16384]")
    corpus = load_frozen_corpus(inputs)
    selected = {function: select_frozen_rows(corpus[function], count)
                for function in functions}
    if mpfr is None:
        mpfr = MPFR()
    files = {}
    for function in functions:
        binary = function == "atan2"
        samples, references = [], []
        for row in selected[function]:
            if binary:
                first, second = row["y"], row["x"]
            else:
                first, second = row["x"], None
            if binary and second is None:
                raise ValueError(f"corpus line for {function} lacks y_bits")
            samples.append((first, second) if binary else (first,))
            references.append(rne_point_bits(mpfr, function, first, second, B64, precisions))
        files[function] = (len(samples),
                           render_frozen_header(function, samples, references))
    outdir = Path(outdir)
    outdir.mkdir(parents=True)
    results = {}
    for function, (sample_count, text) in files.items():
        path = outdir / f"{function}.h"
        data = text.encode("ascii")
        with path.open("xb") as stream:
            stream.write(data)
        results[function] = (sample_count, hashlib.sha256(data).hexdigest())
    return results


def generate_headers_cli(argv):
    """CLI for --generate-headers; kept separate to leave analyzer parsing intact."""
    parser = argparse.ArgumentParser(
        prog="mpfr_accuracy.py --generate-headers",
        description="Generate atan/acos/log10/atan2 frozen oracle headers from a "
                    "caller-supplied function,idx,class,y_bits,x_bits CSV. "
                    "This does not recreate the historical corpus.")
    parser.add_argument("--generate-headers", action="store_true",
                        help="explicit alias; --outdir alone also selects this mode")
    parser.add_argument("--inputs", required=True, type=Path,
                        help="caller-supplied frozen corpus CSV (no default)")
    parser.add_argument("--outdir", required=True, type=Path,
                        help="new directory; refuses to overwrite existing headers")
    parser.add_argument("--count", type=int, default=1024)
    parser.add_argument("--functions", default=",".join(EXTRA_FUNCTIONS))
    parser.add_argument("--precisions", default="512,1024,2048")
    parser.add_argument("--mpfr-library")
    args = parser.parse_args(argv)
    try:
        functions = parse_selection(args.functions, EXTRA_FUNCTIONS, "functions")
        precisions = tuple(int(value) for value in args.precisions.split(","))
        if (not precisions or any(p < 64 or p > 16384 for p in precisions)
                or any(left >= right for left, right in zip(precisions, precisions[1:]))):
            raise ValueError("precisions must strictly increase and each be in [64,16384]")
        mpfr = MPFR(args.mpfr_library)
        print(f"# MPFR {mpfr.version}", flush=True)
        print("# source=caller-supplied CSV; this mode does not regenerate the historical corpus",
              file=sys.stderr, flush=True)
        results = generate_frozen_headers(args.inputs, args.outdir, args.count,
                                          functions, precisions, mpfr=mpfr)
    except (ValueError, OSError, RuntimeError, AttributeError, EOFError) as exc:
        print(f"mpfr_accuracy: {exc}", file=sys.stderr)
        return 2
    for function, (sample_count, digest) in results.items():
        print(f"{function}.h count={sample_count} sha256={digest}", flush=True)
    return 0


def sinf_main(argv):
    parser = argparse.ArgumentParser(
        description="Strict sinf/f32 dual-threshold gate for pre-registered Phase1 lanes.")
    parser.add_argument("lanes", help="lanes CSV or .csv.gz")
    parser.add_argument("--sinf-gate", action="store_true", required=True)
    parser.add_argument("--manifest", required=True, help="p1-samples.csv expected manifest")
    parser.add_argument("--complete", required=True, help="COMPLETE.csv role/value marker")
    parser.add_argument("--lane-sha256", required=True, help="expected lanes file SHA256")
    parser.add_argument("--run-identity", required=True, help="expected identity_sha256")
    parser.add_argument("--cell", default=None,
                        help="judged cell: variable-m2-masked / fixed-m8-unmasked "
                             "(default Nx/1/unmasked for the Phase1 single-cell ledger)")
    parser.add_argument("--mpfr-library")
    parser.add_argument("--precisions", default="512,1024,2048")
    args = parser.parse_args(argv)
    try:
        precisions = tuple(int(value) for value in args.precisions.split(","))
        if precisions != (512, 1024, 2048):
            raise ValueError("sinf gate requires fixed precision ladder 512,1024,2048")
        if not Path(args.lanes).is_file():
            raise ValueError("sinf gates requires a regular lanes file (no stdin)")
        actual_lane_sha = digest_file(args.lanes)
        if actual_lane_sha != args.lane_sha256:
            raise ValueError("lane file SHA256 does not match --lane-sha256")
        cell = None if args.cell is None else parse_sinf_cell(args.cell)
        cell_name = "legacy/Nx/m1/unmasked" if cell is None else "/".join(
            (cell[0], f"m{cell[1]}", cell[2]))
        manifest = load_sinf_manifest(args.manifest)
        code_sha = digest_file(__file__)
        complete = load_sinf_complete(args.complete, args.manifest, actual_lane_sha,
                                      args.run_identity, code_sha,
                                      sibling_dir=Path(args.lanes).resolve().parent, cell=cell)
        lanes, evidence = load_sinf_lanes(args.lanes, manifest, cell)
        mpfr = MPFR(args.mpfr_library)
        print(f"# sinf_gate mpfr_library={mpfr.path} mpfr_version={mpfr.version}", file=sys.stderr)
        print(f"# lane_sha256={actual_lane_sha} run_identity={args.run_identity} "
              f"plan_sha256={complete['pilot_plan_sha256']} code_sha256={code_sha} "
              f"identity_adjudication={complete['identity_adjudication']} cell={cell_name} "
              f"coverage_segments={complete['coverage_segments']}", file=sys.stderr)
        print("# thresholds=1.0,3.5; truth_interval=MPFR RNDD/RNDU; "
              "flags/errno are not gated", file=sys.stderr)
        rows, counts = sinf_gate(manifest, lanes, complete, actual_lane_sha,
                                 args.run_identity, mpfr, precisions, cell=cell, evidence=evidence)
        writer = csv.writer(sys.stdout, lineterminator="\n")
        fields = ("sample_id", "class", "expected_kind", "x_bits", "y_bits",
                  "lower", "upper", "numeric_1_0", "numeric_3_5",
                  "semantic_status", "semantic_reason", "verdict_1_0",
                  "verdict_3_5", "state_ok", "precision", "semantic_ok", "reason")
        writer.writerow(fields)
        for row in rows:
            writer.writerow([row[name] for name in fields])
        print("# summary " + " ".join(f"{k}={v}" for k, v in sorted(counts.items())),
              file=sys.stderr)
        if counts["overall_pass"] != counts["samples"] or counts["overall_pass"] == 0:
            return 1
        return 0
    except (ValueError, OSError, RuntimeError, AttributeError) as exc:
        print(f"sinf_gate: {exc}", file=sys.stderr)
        return 1

# ---------------------------------------------------------------------------
# Opt-in f32 VLA Nx cell gate (cosf).
#
# Scope: one cell = (interface="Nx", LMUL in {1,2,4,8}, mask="unmasked").  The
# installed archive exports only `_ZGV{m}Nxv_cosf`, so masked and fixed-N cells
# are out of scope and are rejected rather than silently skipped.
#
# The gate reads one lanes.csv.gz plus the collector's COMPLETE.csv, re-derives
# truth from the frozen corpus x_bits with MPFR, and judges BOTH thresholds
# (1.0 and 3.5 true-ULP) from the SAME lane rows in one pass: a 1.0 failure
# never stops the 3.5 judgement.  frm/flags/errno are checked from the
# collector's groups.csv.gz as separate state evidence, never folded into the
# numeric verdict.
# ---------------------------------------------------------------------------
CELL_THRESHOLDS = (Fraction(1), Fraction(7, 2))
CELL_THRESHOLD_NAMES = ("1.0", "3.5")
CELL_MASK = "unmasked"
# The MPFR entry point each judged name is bound to.  `cosf` is an f32 format,
# not a separate MPFR function, so the truth comes from plain mpfr_cos.
CELL_MPFR_SYMBOL = {"cosf": TRUTH_SYMBOL["cosf"]}
# The collector fixes the semantic probe grid for cell runs: single-value
# broadcast (so a call's aggregated fflags are attributable to one input) over
# all four entering-VL states.
CELL_SEMANTIC_MIXED = 1
CELL_SEMANTIC_IVS = 4
CELL_CORPUS = {
    "cosf": ("cosf-accuracy-corpus.h", 8192,
             "b45403b56fe43888ce42de3b88fe63a5345b5b709d407fd1817b2c8d45ba1376"),
}
CELL_MANIFEST = "cosf-accuracy-manifest.csv"
CELL_SEMANTICS = "cosf-semantics.h"
CELL_MANIFEST_FIELDS = ("index", "x_bits", "reference_bits", "segment", "expected_kind",
                        "active", "source")
CELL_COMPLETE_KEYS = ("run_role", "archive_sha256", "functions", "interfaces", "lmuls",
                      "samples", "max_instr", "guest_instructions", "exec_status",
                      "observer_sha256", "environment_sha256", "lanes_sha256",
                      "groups_sha256", "coverage_sha256")
CELL_LANE_FIELDS = ("function", "interface", "lmul", "sample_id", "frm", "x_bits",
                    "z_bits", "y_bits")
CELL_GROUP_FIELDS = ("function", "interface", "lmul", "frm", "kind", "group_id", "n",
                     "emitted", "incoming_vl", "frm_after", "flags", "errno")
CELL_SUMMARY_FIELDS = ("function", "interface", "lmul", "mask", "samples", "active",
                       "inactive", "state", "pass_1_0", "fail_1_0", "unresolved_1_0",
                       "ulp_1_0", "pass_3_5", "fail_3_5", "unresolved_3_5", "ulp_3_5",
                       "verdict")


def _c_array(text, name, count):
    match = re.search(r"\b" + re.escape(name) + r"\s*\[[^]]*\]\s*=\s*\{(.*?)\};", text, re.S)
    if not match:
        raise ValueError("frozen corpus header lacks array " + name)
    values = [int(token, 16) for token in re.findall(r"0x[0-9a-fA-F]+", match[1])]
    if len(values) != count:
        raise ValueError(f"frozen corpus array {name} has {len(values)} points, expected {count}")
    return values


def load_cell_corpus(directory, function):
    directory = Path(directory)
    name, count, digest = CELL_CORPUS[function]
    path = directory / name
    if not path.is_file():
        raise ValueError("frozen accuracy corpus header is missing: " + str(path))
    if digest_file(path) != digest:
        raise ValueError("frozen accuracy corpus header SHA256 does not match the registered identity: " + name)
    text = path.read_text(encoding="ascii")
    xs = _c_array(text, "input_bits", count)
    refs = _c_array(text, "reference_bits", count)
    manifest_path = directory / CELL_MANIFEST
    if not manifest_path.is_file():
        raise ValueError("frozen accuracy corpus manifest is missing: " + str(manifest_path))
    rows, header = _sinf_load_csv(manifest_path)
    missing = [field for field in CELL_MANIFEST_FIELDS if field not in header]
    if missing:
        raise ValueError("accuracy manifest missing columns: " + ",".join(missing))
    if len(rows) != count:
        raise ValueError(f"accuracy manifest has {len(rows)} rows, expected {count}")
    segments, kinds, active = [], [], []
    for index, row in enumerate(rows):
        if int(row["index"]) != index:
            raise ValueError("accuracy manifest indexes are not contiguous")
        if int(row["x_bits"], 16) != xs[index] or int(row["reference_bits"], 16) != refs[index]:
            raise ValueError(f"accuracy manifest row {index} disagrees with the corpus header")
        if row["active"] not in ("0", "1"):
            raise ValueError(f"accuracy manifest row {index} has an invalid active flag")
        segments.append(row["segment"])
        kinds.append(row["expected_kind"])
        active.append(row["active"] == "1")
    return {"x": xs, "reference": refs, "segment": segments, "kind": kinds,
            "active": active, "count": count, "sha256": digest}


def load_cell_semantics(directory, function):
    path = Path(directory) / CELL_SEMANTICS
    if not path.is_file():
        raise ValueError("frozen semantic table is missing: " + str(path))
    text = path.read_text(encoding="utf-8")
    match = re.search(r"static const uint32_t\s+\w*semantic\w*\s*\[\s*\]\s*\[\s*2\s*\]\s*=\s*\{(.*?)\n\s*\};",
                      text, re.S)
    if not match:
        raise ValueError("frozen semantic table was not found in " + str(path))
    pairs = [(int(a, 16), int(b, 16)) for a, b in
             re.findall(r"\{\s*0x([0-9a-fA-F]+)[uU]?\s*,\s*0x([0-9a-fA-F]+)[uU]?\s*\}", match[1])]
    if not pairs:
        raise ValueError("frozen semantic table is empty")
    return path, pairs


def load_cell_complete(path, lane_sha, function, interfaces, lmuls, samples):
    rows, header = _sinf_load_csv(path)
    values = {}
    for row in rows:
        role = (row.get("role") or "").strip()
        if role in values:
            raise ValueError("COMPLETE.csv repeats role " + role)
        values[role] = (row.get("value") or "").strip()
    missing = [key for key in CELL_COMPLETE_KEYS if key not in values]
    if missing:
        raise ValueError("COMPLETE.csv is missing roles: " + ",".join(missing))
    if values["lanes_sha256"] != lane_sha:
        raise ValueError("COMPLETE.csv lanes_sha256 does not match the judged lanes file")
    if values["functions"] != function:
        raise ValueError("COMPLETE.csv functions does not match --functions")
    if values["interfaces"] != ",".join(interfaces):
        raise ValueError("COMPLETE.csv interfaces does not match --interfaces")
    if values["lmuls"] != ",".join(str(lmul) for lmul in lmuls):
        raise ValueError("COMPLETE.csv lmuls does not match --lmuls")
    if values["samples"] != str(samples):
        raise ValueError("COMPLETE.csv samples does not match --samples")
    if values["exec_status"] != "complete":
        raise ValueError("COMPLETE.csv execution status is not complete: " + values["exec_status"])
    if not HEX64.fullmatch(values["archive_sha256"]):
        raise ValueError("COMPLETE.csv archive_sha256 is not a SHA256")
    if not values["guest_instructions"].isdigit() or not values["max_instr"].isdigit():
        raise ValueError("COMPLETE.csv instruction accounting is not numeric")
    if int(values["guest_instructions"]) >= int(values["max_instr"]):
        raise ValueError("COMPLETE.csv guest_instructions must be below the remembered cap")
    return values


def load_cell_lanes(path, function, interfaces, lmuls, samples, total):
    rows, header = _sinf_load_csv(path)
    missing = [field for field in CELL_LANE_FIELDS if field not in header]
    if missing:
        raise ValueError("lanes file is missing columns: " + ",".join(missing))
    lanes = {}
    for row in rows:
        if row["function"] != function:
            raise ValueError(f"lanes file mixes functions: {row['function']!r}")
        interface = row["interface"]
        if interface not in interfaces:
            raise ValueError(f"lanes file carries an unexpected interface: {interface!r}")
        lmul = int(row["lmul"])
        if lmul not in lmuls:
            raise ValueError(f"lanes file carries an unexpected LMUL: {lmul}")
        match = re.fullmatch(r"C([0-9]+)", row["sample_id"])
        if not match:
            raise ValueError(f"corpus lanes must be C<i>, got {row['sample_id']!r}")
        index = int(match[1])
        if index >= samples:
            raise ValueError(f"lanes file carries C{index} beyond --samples {samples}")
        if int(row["frm"]) != 0:
            continue  # only the RNE lane is judged
        if row["z_bits"]:
            raise ValueError("unary cosf lanes must have an empty z_bits")
        key = (interface, lmul, index)
        if key in lanes:
            raise ValueError(f"duplicate judged lane for {interface}/m{lmul}/C{index}")
        lanes[key] = (int(row["x_bits"], 16), int(row["y_bits"], 16))
    expected = len(interfaces) * len(lmuls) * samples
    if len(lanes) != expected:
        raise ValueError(f"lanes file has {len(lanes)} judged rows, expected {expected}")
    return lanes


def load_cell_state(path, function, semantics, interfaces, lmuls, samples, total):
    """Check frm restoration, errno, sticky-flag range and special-value flags.

    Only per-call evidence is available (fflags are aggregated for the whole
    call), so flags are gated for the single-value semantic probes, where one
    input is broadcast across every lane, and reported as evidence for corpus
    groups that mix several inputs.
    """
    rows, header = _sinf_load_csv(path)
    missing = [field for field in CELL_GROUP_FIELDS if field not in header]
    if missing:
        raise ValueError("groups file is missing columns: " + ",".join(missing))
    nsem = len(semantics)
    counts = {"groups": 0, "state_fail": 0, "flag_fail": 0, "flag_evidence": 0}
    problems = []
    for row in rows:
        counts["groups"] += 1
        frm = int(row["frm"])
        after = int(row["frm_after"])
        flags = int(row["flags"])
        errno_value = int(row["errno"])
        if frm != 0 or after != 0 or errno_value != 0 or not 0 <= flags <= 31:
            counts["state_fail"] += 1
            problems.append(f"{row['kind']}{row['group_id']}: frm {frm}->{after} "
                            f"flags {flags} errno {errno_value}")
            continue
        if row["kind"] != "S":
            continue
        group = int(row["group_id"])
        if not 0 <= group < nsem * CELL_SEMANTIC_IVS:
            counts["state_fail"] += 1
            problems.append(f"semantic group id out of range: {group}")
            continue
        index = group // CELL_SEMANTIC_IVS
        entering = group % CELL_SEMANTIC_IVS
        x = semantics[index][0]
        kind = ieee_kind(x, B32)
        invalid = flags & 16
        if entering == 0:
            # vl=0 processes no element, so no exception may be raised.
            if invalid:
                counts["flag_fail"] += 1
                problems.append(f"semantic {index} entered with vl=0 but raised NV")
            continue
        want = kind in ("inf", "nan") and (kind == "inf" or not (x & (1 << 22)))
        if bool(invalid) != bool(want):
            counts["flag_fail"] += 1
            problems.append(f"semantic {index} (0x{x:08x}) NV={bool(invalid)} expected {bool(want)}")
    return counts, problems


def certify_cell(mpfr, function, x_bits, y_bits, precisions):
    """Judge one f32 cell output against both true-ULP thresholds at once."""
    fmt = B32
    xkind = ieee_kind(x_bits, fmt)
    ykind = ieee_kind(y_bits, fmt)
    result = {"x_bits": x_bits, "y_bits": y_bits, "expected_kind": xkind,
              "lower": None, "upper": None, "precision": 0,
              "numeric_1_0": "unresolved", "numeric_3_5": "unresolved",
              "semantic": "unresolved", "reason": "",
              "verdict_1_0": "unresolved", "verdict_3_5": "unresolved"}

    def finish(numeric10, numeric35, semantic, reason):
        result.update(numeric_1_0=numeric10, numeric_3_5=numeric35,
                      semantic=semantic, reason=reason,
                      verdict_1_0=_sinf_gate_verdict(numeric10, semantic),
                      verdict_3_5=_sinf_gate_verdict(numeric35, semantic))
        return result

    if xkind in ("nan", "inf"):
        quiet = ykind == "nan" and bool(y_bits & (1 << (fmt.frac - 1)))
        return finish("n/a", "n/a", "pass" if quiet else "fail",
                      f"{xkind}_expected_qnan" if quiet else f"{xkind}_output_not_qnan")

    if xkind == "zero":
        # cos(+/-0) is exactly 1 in every rounding mode; the zero sign is
        # irrelevant to the result and is not a semantic failure.
        if ykind in ("normal", "subnormal", "zero"):
            error = abs(ieee_fraction(y_bits, fmt) - 1) / _sinf_spacing(Fraction(1), fmt)
            numeric10 = _sinf_verdict(error, error, CELL_THRESHOLDS[0])
            numeric35 = _sinf_verdict(error, error, CELL_THRESHOLDS[1])
            result.update(lower=error, upper=error, precision=0)
            exact = y_bits == 0x3F800000
            return finish(numeric10, numeric35, "pass" if exact else "fail",
                          "zero_input_exact_one" if exact else "zero_input_not_one")
        return finish("unresolved", "unresolved", "fail", "zero_input_nonfinite_output")

    if ykind not in ("normal", "subnormal", "zero"):
        return finish("fail", "fail", "fail", "finite_truth_nonfinite_output")

    last = None
    for precision in precisions:
        bounds, _signs, status = mpfr.bounds(function, x_bits, None, fmt, precision)
        if status != "ok":
            last = (None, None, precision, "unresolved", "unresolved", "unresolved", status)
            continue
        try:
            lower, upper = _sinf_metrics(bounds, y_bits, fmt)
        except ValueError as exc:
            last = (None, None, precision, "unresolved", "unresolved", "unresolved", str(exc))
            continue
        numeric10 = _sinf_verdict(lower, upper, CELL_THRESHOLDS[0])
        numeric35 = _sinf_verdict(lower, upper, CELL_THRESHOLDS[1])
        semantic, reason = "pass", ""
        if ykind == "zero":
            sign = _truth_sign(bounds)
            if sign is None:
                semantic, reason = "unresolved", "truth_sign_unresolved"
            elif sign == 0:
                semantic, reason = "unresolved", "truth_sign_zero_unresolved"
            elif sign != (-1 if bool(y_bits & fmt.sign) else 1):
                semantic, reason = "fail", "zero_sign_mismatch"
        last = (lower, upper, precision, numeric10, numeric35, semantic, reason)
        if (numeric10 != "unresolved" and numeric35 != "unresolved"
                and semantic != "unresolved"):
            break
    lower, upper, precision, numeric10, numeric35, semantic, reason = last
    result.update(lower=lower, upper=upper, precision=precision)
    return finish(numeric10, numeric35, semantic, reason)


def cell_gate(corpus, semantics, lanes, function, interfaces, lmuls, samples,
              mpfr, precisions):
    total = corpus["count"]
    indices = [i * total // samples for i in range(samples)]
    per_sample = []
    summary = []
    for interface in interfaces:
        for lmul in lmuls:
            counters = {"samples": 0, "active": 0, "inactive": 0}
            verdicts = {name: {"pass": 0, "fail": 0, "unresolved": 0}
                        for name in CELL_THRESHOLD_NAMES}
            # The true-ULP upper bound is a property of the sample, not of the
            # tier, so one maximum serves both columns: the tiers differ only in
            # the pass/fail/unresolved verdict judged from that same bound.
            worst = None
            for index in range(samples):
                x, y = lanes[(interface, lmul, index)]
                corpus_index = indices[index]
                if x != corpus["x"][corpus_index]:
                    raise ValueError(f"{interface}/m{lmul}/C{index} input bits disagree with "
                                     f"frozen corpus index {corpus_index}")
                row = certify_cell(mpfr, function, x, y, precisions)
                row.update(function=function, interface=interface, lmul=str(lmul),
                           sample_id=f"C{index}", corpus_index=corpus_index,
                           segment=corpus["segment"][corpus_index],
                           active=corpus["active"][corpus_index],
                           expected_kind_corpus=corpus["kind"][corpus_index])
                per_sample.append(row)
                counters["samples"] += 1
                counters["active" if corpus["active"][corpus_index] else "inactive"] += 1
                if row["upper"] is not None:
                    value = float(row["upper"])
                    if worst is None or value > worst:
                        worst = value
                for name in CELL_THRESHOLD_NAMES:
                    verdict = row["verdict_" + name.replace(".", "_")]
                    verdicts[name][verdict] += 1
            cell = {"function": function, "interface": interface, "lmul": str(lmul),
                    "mask": CELL_MASK, "samples": counters["samples"],
                    "active": counters["active"], "inactive": counters["inactive"]}
            for name in CELL_THRESHOLD_NAMES:
                key = name.replace(".", "_")
                cell["pass_" + key] = verdicts[name]["pass"]
                cell["fail_" + key] = verdicts[name]["fail"]
                cell["unresolved_" + key] = verdicts[name]["unresolved"]
                cell["ulp_" + key] = f"{worst:.6f}" if worst is not None else "0.000000"
            bad = any(verdicts[name]["fail"] or verdicts[name]["unresolved"]
                      for name in CELL_THRESHOLD_NAMES)
            cell["verdict"] = "fail" if any(verdicts[name]["fail"] for name in CELL_THRESHOLD_NAMES) \
                else "unresolved" if bad else "pass"
            cell["state"] = "not_checked"
            summary.append(cell)
    return summary, per_sample


def cell_evidence(directory, summary, complete, lane_sha, source, refmodel, dram, command):
    directory = Path(directory)
    if directory.exists():
        raise ValueError("evidence directory must not exist: " + str(directory))
    directory.mkdir(parents=True)
    with (directory / "summary.tsv").open("w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
        writer.writerow(CELL_SUMMARY_FIELDS)
        for row in summary:
            writer.writerow([row[field] for field in CELL_SUMMARY_FIELDS])
    identity = "@".join((source, complete["archive_sha256"], refmodel, dram, "vlen128"))
    (directory / "identity.txt").write_text(
        identity + "\n"
        + f"archive_sha256: {complete['archive_sha256']}\n"
        + f"observer_sha256: {complete['observer_sha256']}\n"
        + f"environment_sha256: {complete['environment_sha256']}\n"
        + f"lanes_sha256: {lane_sha}\n"
        + f"guest_instructions: {complete['guest_instructions']}\n"
        + f"instr_cap: {complete['max_instr']}\n"
        + f"exec_status: {complete['exec_status']}\n", encoding="utf-8")
    (directory / "command.txt").write_text(command.rstrip("\n") + "\n", encoding="utf-8")
    lines = []
    for name in ("summary.tsv", "identity.txt", "command.txt"):
        lines.append(f"{digest_file(directory / name)}  {name}")
    (directory / "SHA256SUMS").write_text("\n".join(lines) + "\n", encoding="utf-8")
    return identity


def cell_main(argv):
    parser = argparse.ArgumentParser(
        description="Strict f32 VLA Nx dual-threshold (1.0/3.5 true-ULP) cell gate.")
    parser.add_argument("lanes", help="lanes CSV or .csv.gz produced by rounding_accuracy.py analyze")
    parser.add_argument("--cell-gate", action="store_true", required=True)
    parser.add_argument("--complete", required=True, help="collector COMPLETE.csv")
    parser.add_argument("--oracle-dir", required=True, help="frozen accuracy corpus directory")
    parser.add_argument("--groups", help="collector groups.csv.gz for state/flags evidence")
    parser.add_argument("--functions", default="cosf")
    parser.add_argument("--interfaces", default="Nx")
    parser.add_argument("--lmuls", required=True, help="judged LMULs, e.g. 1 or 1,2,4,8")
    parser.add_argument("--samples", type=int, required=True)
    parser.add_argument("--max-ulp", default="1.0,3.5",
                        help="the two true-ULP thresholds, judged from the same lanes")
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path,
                        help="also write the summary.tsv/identity.txt/command.txt/SHA256SUMS package")
    parser.add_argument("--source", default="glibc",
                        help="source name for the evidence identity string")
    parser.add_argument("--refmodel", default="nemu+mpfr",
                        help="reference-model segment of the evidence identity string")
    parser.add_argument("--dram", default="nodram",
                        help="DRAM segment of the evidence identity string")
    parser.add_argument("--command", default="", help="reproduce command text for command.txt")
    parser.add_argument("--mpfr-library")
    parser.add_argument("--precisions", default="512,1024,2048")
    args = parser.parse_args(argv)
    try:
        precisions = tuple(int(value) for value in args.precisions.split(","))
        if precisions != (512, 1024, 2048):
            raise ValueError("the cell gate requires the fixed precision ladder 512,1024,2048")
        thresholds = tuple(Fraction(value) for value in args.max_ulp.split(","))
        if sorted(thresholds) != sorted(CELL_THRESHOLDS):
            raise ValueError("--max-ulp must name exactly the two thresholds 1.0 and 3.5")
        functions = parse_selection(args.functions, CELL_FUNCTIONS, "functions")
        if len(functions) != 1:
            raise ValueError("the cell gate judges one function per run")
        function = functions[0]
        interfaces = parse_selection(args.interfaces, ("Nx",), "interfaces")
        lmuls = tuple(int(value) for value in args.lmuls.split(","))
        if not lmuls or any(lmul not in (1, 2, 4, 8) for lmul in lmuls):
            raise ValueError("--lmuls must be a subset of 1,2,4,8")
        if len(set(lmuls)) != len(lmuls):
            raise ValueError("--lmuls must not repeat a cell")
        if args.samples <= 0:
            raise ValueError("--samples must be positive")
        if args.out_dir.exists():
            raise ValueError("--out-dir must not exist: " + str(args.out_dir))
        if not Path(args.lanes).is_file():
            raise ValueError("the cell gate requires a regular lanes file (no stdin)")
        lane_sha = digest_file(args.lanes)
        corpus = load_cell_corpus(args.oracle_dir, function)
        if args.samples > corpus["count"]:
            raise ValueError(f"--samples {args.samples} exceeds the frozen corpus "
                             f"({corpus['count']} points)")
        semantics_path, semantics = load_cell_semantics(args.oracle_dir, function)
        complete = load_cell_complete(args.complete, lane_sha, function, interfaces,
                                     lmuls, args.samples)
        lanes = load_cell_lanes(args.lanes, function, interfaces, lmuls, args.samples,
                                corpus["count"])
        state = None
        if args.groups:
            state, problems = load_cell_state(args.groups, function, semantics, interfaces,
                                              lmuls, args.samples, corpus["count"])
            for line in problems[:20]:
                print("# state " + line, file=sys.stderr)
        else:
            problems = []
            print("# no --groups: frm/flags/errno state evidence is not gated", file=sys.stderr)
        mpfr = MPFR(args.mpfr_library)
        print(f"# cell_gate mpfr_library={mpfr.path} mpfr_version={mpfr.version} "
              f"truth=mpfr_{CELL_MPFR_SYMBOL[function]}", file=sys.stderr)
        print(f"# lane_sha256={lane_sha} corpus_sha256={corpus['sha256']} "
              f"semantics_sha256={digest_file(semantics_path)} "
              f"functions={function} interfaces={','.join(interfaces)} "
              f"lmuls={','.join(str(l) for l in lmuls)} samples={args.samples} "
              f"thresholds={','.join(CELL_THRESHOLD_NAMES)}", file=sys.stderr)
        summary, per_sample = cell_gate(corpus, semantics, lanes, function, interfaces,
                                       lmuls, args.samples, mpfr, precisions)
        args.out_dir.mkdir(parents=True)
        sample_fields = ("function", "interface", "lmul", "sample_id", "corpus_index",
                         "segment", "active", "expected_kind_corpus", "x_bits", "y_bits",
                         "lower", "upper", "precision", "numeric_1_0", "numeric_3_5",
                         "semantic", "verdict_1_0", "verdict_3_5", "reason")
        with (args.out_dir / "ulp-per-sample.csv").open("w", newline="", encoding="utf-8") as stream:
            writer = csv.writer(stream, lineterminator="\n")
            writer.writerow(sample_fields)
            for row in per_sample:
                writer.writerow([
                    row["function"], row["interface"], row["lmul"], row["sample_id"],
                    row["corpus_index"], row["segment"], int(row["active"]),
                    row["expected_kind_corpus"], f"{row['x_bits']:08x}", f"{row['y_bits']:08x}",
                    "" if row["lower"] is None else f"{float(row['lower']):.6f}",
                    "" if row["upper"] is None else f"{float(row['upper']):.6f}",
                    row["precision"], row["numeric_1_0"], row["numeric_3_5"],
                    row["semantic"], row["verdict_1_0"], row["verdict_3_5"], row["reason"]])
        state_status = "not_checked"
        if state is not None:
            state_status = "pass" if (state["state_fail"] == 0 and state["flag_fail"] == 0) else "fail"
            with (args.out_dir / "state-check.tsv").open("w", newline="", encoding="utf-8") as stream:
                writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
                writer.writerow(("check", "count"))
                for key in ("groups", "state_fail", "flag_fail", "flag_evidence"):
                    writer.writerow((key, state[key]))
                writer.writerow(("status", state_status))
        for row in summary:
            row["state"] = state_status
        with (args.out_dir / "summary.tsv").open("w", newline="", encoding="utf-8") as stream:
            writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
            writer.writerow(CELL_SUMMARY_FIELDS)
            for row in summary:
                writer.writerow([row[field] for field in CELL_SUMMARY_FIELDS])
        failed = [row for row in summary if row["verdict"] != "pass"]
        narrative = (f"# cells={len(summary)} failed_or_unresolved={len(failed)} "
                     f"state={state_status} "
                     f"thresholds={','.join(CELL_THRESHOLD_NAMES)} "
                     f"(both judged from the same lanes)")
        print(narrative, file=sys.stderr)
        ok = not failed and state_status in ("pass", "not_checked")
        if args.evidence_dir is not None:
            identity = cell_evidence(args.evidence_dir, summary, complete, lane_sha,
                                     args.source, args.refmodel, args.dram, args.command)
            print(f"# evidence={args.evidence_dir} identity={identity}", file=sys.stderr)
        if not ok:
            return 1
        return 0
    except (ValueError, OSError, RuntimeError, AttributeError) as exc:
        print(f"cell_gate: {exc}", file=sys.stderr)
        return 1

def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    # Strict sinf/f32 dual-threshold gate keeps its own parser and identity
    # checks; it never shares the legacy analyzer's implicit defaults.
    if "--sinf-gate" in argv:
        return sinf_main(argv)
    # Opt-in f32 VLA Nx cell gate: own parser, dual thresholds, own identity.
    if "--cell-gate" in argv:
        return cell_main(argv)
    # The historical generator used --inputs/--outdir without a mode flag;
    # accept both spellings while keeping the analyzer parser untouched.
    if any(arg == "--generate-headers" or arg == "--outdir"
           or arg.startswith("--outdir=") for arg in argv):
        return generate_headers_cli(argv)
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("input", help="input CSV or .csv.gz path; - for stdin without input SHA")
    parser.add_argument("--oracle-dir", required=True, help="explicit frozen oracle-headers or perf header directory")
    parser.add_argument("--profile", required=True, choices=("unit", "perf"), help="frozen input corpus identity")
    parser.add_argument("--functions", default=",".join(FUNCTIONS), help="expected comma-separated function names (default: legacy seven)")
    parser.add_argument("--interfaces", default="Nx,array", help="expected interfaces, Nx,array")
    parser.add_argument("--lmuls", default="1,2", help="expected LMULs, 1,2")
    parser.add_argument("--mpfr-library", help="explicit MPFR library with validated standard LP64 MPFR/GMP ABI only")
    parser.add_argument("--precisions", default="512,1024,2048", help="increasing MPFR bit precisions (default: 512,1024,2048)")
    parser.add_argument("--samples", type=int,
                        help="RNE truth gate: samples per scope; C<i> maps to frozen index i*total//N (requires --max-ulp and --profile unit)")
    parser.add_argument("--max-ulp",
                        help="RNE truth gate: maximum exact absolute ULP error, e.g. 1 or 0.5 (requires --samples)")
    parser.add_argument("--capture-complete", type=Path,
                        help="verify lane SHA against rounding_accuracy.py analyze's COMPLETE.csv (RNE gate only)")
    args = parser.parse_args(argv)
    gate_mode = args.samples is not None or args.max_ulp is not None
    if (args.samples is None) != (args.max_ulp is None):
        parser.error("--samples and --max-ulp must be given together")
    if args.capture_complete and not gate_mode:
        parser.error("--capture-complete requires RNE gate mode")
    try:
        precisions = tuple(int(v) for v in args.precisions.split(","))
        if not precisions or any(p < 64 or p > 16384 for p in precisions) or any(a >= b for a, b in zip(precisions, precisions[1:])):
            raise ValueError("precisions must strictly increase and each be in [64,16384]")
        functions = parse_selection(args.functions, ALL_FUNCTIONS, "functions")
        if any(function in CELL_FUNCTIONS for function in functions):
            raise ValueError("cosf is judged by --cell-gate, not by the legacy nine-column analyzer")
        interfaces = parse_selection(args.interfaces, ("Nx", "array"), "interfaces")
        lmuls = parse_selection(args.lmuls, ("1", "2"), "LMULs")
        threshold = None
        if gate_mode:
            if args.profile != "unit":
                raise ValueError("gate mode (--samples/--max-ulp) requires --profile unit")
            threshold = Fraction(args.max_ulp)
            if threshold < 0:
                raise ValueError("--max-ulp must be non-negative")
            if args.samples <= 0:
                raise ValueError("--samples must be positive")
            for function in functions:
                if args.samples > UNIT[function][1]:
                    raise ValueError(f"--samples {args.samples} exceeds frozen total "
                                     f"{UNIT[function][1]} for {function}")
            expected = {(f, interface, lmul): args.samples
                        for f in functions for interface in interfaces for lmul in lmuls}
        else:
            expected = {(f, interface, lmul): (UNIT[f][1] if args.profile == "unit" else 1024)
                        for f in functions for interface in interfaces for lmul in lmuls}
        oracles = load_oracles(args.oracle_dir, args.profile, functions)
        mpfr = MPFR(args.mpfr_library)
        input_hash = "stdin-unavailable" if args.input == "-" else digest_file(args.input)
        code_hash = digest_file(__file__)
        complete_hash = (capture_identity(args.capture_complete, args.input, input_hash, functions)
                         if args.capture_complete else "unverified")
        print(f"# mpfr_library={mpfr.path} mpfr_version={mpfr.version} emin={mpfr.get_emin()} emax={mpfr.get_emax()}", file=sys.stderr)
        print(f"# input_sha256={input_hash} code_sha256={code_hash} precisions={','.join(map(str, precisions))} bounds=RNDD,RNDU", file=sys.stderr)
        if gate_mode:
            print(f"# gate=RNE profile={args.profile} samples={args.samples} max_ulp={threshold} "
                  f"functions={args.functions} interfaces={args.interfaces} lmuls={args.lmuls}", file=sys.stderr)
            print("# C<i> maps to frozen header index i*total//N; frozen ref_bits is identity + one diagnostic column; verdict uses MPFR truth bounds", file=sys.stderr)
            print(f"# capture_complete_sha256={complete_hash}; S lanes are judged per lane; S coverage requires checked capture", file=sys.stderr)
            print("# GATE_NONPASS columns: record,function,interface,lmul,sample_id,sample_kind,verdict,category,lower,upper,x_bits,z_bits,got_bits,expected_bits,precision", file=sys.stderr)
        else:
            print(f"# profile={args.profile} functions={args.functions} interfaces={args.interfaces} lmuls={args.lmuls}", file=sys.stderr)
            print("# C=frozen_corpus; S=semantic_unvalidated_separate; comparisons=mode_vs_RNE_absolute_real_error", file=sys.stderr)
            print("# rne_ref_ulp is ignored; RMM is not MPFR_RNDA; zero signs counted separately", file=sys.stderr)
            print("# REFERENCE_MISMATCH columns: record,function,interface,lmul,sample_id,status,x_bits,z_bits,ref_bits", file=sys.stderr)
        stats = collections.Counter()
        ref_failures = 0
        if args.input == "-":
            inp = sys.stdin
        elif args.input.endswith(".gz"):
            inp = gzip.open(args.input, mode="rt", newline="", encoding="utf-8")
        else:
            inp = open(args.input, newline="", encoding="utf-8")
        try:
            reader = csv.DictReader(inp)
            if gate_mode:
                return gate_analyse(reader, expected, oracles, mpfr,
                                    args.samples, threshold, precisions)
            for key, rows in groups(reader, expected):
                sample_kind = "corpus_C" if key[3].startswith("C") else "semantic_S_unvalidated"
                if sample_kind == "corpus_C":
                    index = int(key[3][1:])
                    xx, zz, rr = oracles[key[0]]
                    actual = rows["RNE"][:3]
                    want = (xx[index], zz[index] if zz is not None else None, rr[index])
                    if actual != want:
                        raise ValueError(f"{key}: x/z/ref differs from frozen header")
                category, refstatus, comparisons, errors, precision = analyze_group(mpfr, key, rows, precisions)
                if sample_kind == "corpus_C" and refstatus in ("mismatch", "zero_sign_mismatch"):
                    ref_failures += 1
                    write_reference_failure(sys.stderr, key, rows["RNE"], refstatus)
                group = key[:3] + (sample_kind,)
                for mode in MODES:
                    prefix = group + (mode,)
                    stats[prefix + ("samples", "total")] += 1
                    stats[prefix + ("truth", category)] += 1
                    stats[prefix + ("reference", refstatus)] += 1
                    x, z, _, got = rows[mode]
                    fmt = B32 if key[0] in ("logf", "expf") else B64
                    stats[prefix + ("input_x", ieee_detailed_kind(x, fmt))] += 1
                    if z is not None:
                        stats[prefix + ("input_z", ieee_detailed_kind(z, fmt))] += 1
                    stats[prefix + ("output", ieee_detailed_kind(got, fmt))] += 1
                    stats[prefix + ("comparison", comparisons[mode])] += 1
                    got_kind = ieee_kind(got, fmt)
                    baseline_kind = ieee_kind(rows["RNE"][3], fmt)
                    finite_truth_categories = NUMERICAL_CATEGORIES + ("outside_target_range", "cross_target_range", "cross_minnormal", "cross_zero")
                    if category in finite_truth_categories:
                        stats[prefix + ("finite_truth_output", got_kind)] += 1
                    else:
                        stats[prefix + ("finite_truth_output", "truth_not_proved_finite")] += 1
                    if category not in NUMERICAL_CATEGORIES:
                        reason = "truth_" + category
                    elif got_kind in ("inf", "nan"):
                        reason = "finite_truth_output_" + got_kind
                    elif baseline_kind in ("inf", "nan"):
                        reason = "finite_truth_rne_output_" + baseline_kind
                    elif comparisons[mode] == "unresolved":
                        reason = "midpoint_unresolved"
                    else:
                        reason = "comparable"
                    stats[prefix + ("comparison_eligibility", reason)] += 1
                    stats[prefix + ("absolute_error_ulp_bin", errors[mode])] += 1
                    stats[prefix + ("precision_bits", str(precision))] += 1
        finally:
            if inp is not sys.stdin:
                inp.close()
        writer = csv.writer(sys.stdout, lineterminator="\n")
        writer.writerow(("function", "interface", "lmul", "sample_kind", "frm", "metric", "category", "count"))
        for key, count in sorted(stats.items()):
            writer.writerow((*key, count))
        print(f"# reference_mismatch_groups={ref_failures}; unresolved/special references are not a full verification", file=sys.stderr)
        return 1 if ref_failures else 0
    except (ValueError, OSError, RuntimeError, AttributeError, EOFError, ZeroDivisionError) as exc:
        print(f"mpfr_accuracy: {exc}", file=sys.stderr)
        return 2 if gate_mode else 1


if __name__ == "__main__":
    raise SystemExit(main())
