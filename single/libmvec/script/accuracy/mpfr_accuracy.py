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
import errno as errno_module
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
# The registered families and all per-function lists come from the one registry
# module instead of being copied into this analyzer.
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from function_registry import (  # noqa: E402
    ACCURACY_CELL_FUNCTIONS,
    ACCURACY_EXTRA_FUNCTIONS,
    ACCURACY_LEGACY_FUNCTIONS,
    ACCURACY_UNIT,
    BINARY_FUNCTIONS as REGISTRY_BINARY_FUNCTIONS,
    CELL_CORPUS as REGISTRY_CELL_CORPUS,
    CELL_CORPUS_ARRAYS as REGISTRY_CELL_CORPUS_ARRAYS,
    CELL_CORPUS_MANIFEST as REGISTRY_CELL_CORPUS_MANIFEST,
    CELL_CORPUS_SEMANTICS as REGISTRY_CELL_CORPUS_SEMANTICS,
    CELL_DIRECTED_FUNCTIONS as REGISTRY_CELL_DIRECTED_FUNCTIONS,
    CELL_HARD_GATE as REGISTRY_CELL_HARD_GATE,
    CELL_LMULS as REGISTRY_CELL_LMULS,
    CELL_MANIFEST as REGISTRY_CELL_MANIFEST,
    CELL_SEMANTICS as REGISTRY_CELL_SEMANTICS,
    CELL_SEMANTIC_MODEL as REGISTRY_CELL_SEMANTIC_MODEL,
    CELL_STATE_MODEL as REGISTRY_CELL_STATE_MODEL,
    CELL_TRUTH as REGISTRY_CELL_TRUTH,
    ROLES,
    function_sew,
)
FUNCTIONS = ACCURACY_LEGACY_FUNCTIONS
EXTRA_FUNCTIONS = ACCURACY_EXTRA_FUNCTIONS
CELL_FUNCTIONS = ACCURACY_CELL_FUNCTIONS
ALL_FUNCTIONS = FUNCTIONS + EXTRA_FUNCTIONS + CELL_FUNCTIONS
# Registration of the true-value MPFR entry point per collected function name.
# The f32 cell families are IEEE formats, not separate MPFR functions: the B32
# Format carries the width and precision, so each oracle is the registry's
# truth symbol for that function.
TRUTH_SYMBOL = dict(REGISTRY_CELL_TRUTH)
# Two-real-operand functions: z_bits is the second operand (pow base/exp,
# atan2 y/x).  The cell families are unary, so the registry's binary build
# family narrowed to the accuracy corpus names is the authoritative set.
BINARY = tuple(n for n in FUNCTIONS + EXTRA_FUNCTIONS if n in REGISTRY_BINARY_FUNCTIONS)
# Frozen experiment identities, not inputs inferred from the current directory.
# The cell path owns its corpus through CELL_CORPUS; the legacy and extra
# corpora are pinned here from the same registry that owns every other
# per-function capability.
UNIT = dict(ACCURACY_UNIT)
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
    def __init__(self, library=None, *, operations=None):
        """Bind the legacy registry, or an explicit {name: (symbol, arity)} map."""
        path = library or ctypes.util.find_library("mpfr")
        if not path:
            raise RuntimeError("libmpfr was not found")
        self.path = path
        self.lib = ctypes.CDLL(path)
        p = ctypes.POINTER(MpfrStruct)
        long, integer = ctypes.c_long, ctypes.c_int
        if ctypes.sizeof(ctypes.c_void_p) != 8 or ctypes.sizeof(long) != 8:
            raise RuntimeError("ctypes MPFR binding requires an LP64 host")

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
        self.arities = {}
        legacy = operations is None
        if legacy:
            operations = {name: (TRUTH_SYMBOL.get(name, name), 2 if name in BINARY else 1)
                          for name in ALL_FUNCTIONS}
        for name, (symbol, arity) in operations.items():
            if not re.fullmatch(r"[a-z][a-z0-9_]*", symbol) or arity not in (1, 2):
                raise ValueError(f"invalid real MPFR operation: {name} -> {symbol}/{arity}")
            try:
                self.ops[name] = bind("mpfr_" + symbol, [p] * (arity + 1) + [integer], integer)
            except AttributeError as exc:
                raise ValueError(f"MPFR {self.version} lacks mpfr_{symbol} for {name}") from exc
            self.arities[name] = arity
            # Preserve the legacy convenience names and their input arity.
            if legacy and symbol != name:
                self.ops[symbol] = self.ops[name]
                self.arities[symbol] = arity
                self.ops[symbol] = self.ops[name]
                self.arities[symbol] = arity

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
            binary = self.arities[function] == 2
            if binary:
                self.set_ieee(z, zbits, fmt)
            results, flags = [], []
            for out, rnd in ((lower, RNDD), (upper, RNDU)):
                self.clear_flags()
                if binary:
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
            binary = self.arities[function] == 2
            if binary:
                self.set_ieee_all(z, zbits, fmt)
            operands = (x, z) if binary else (x,)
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
        if function not in ALL_FUNCTIONS or row["interface"] not in ("Nx", "array", "scalar") or row["lmul"] not in ("1", "2") or not row["sample_id"]:
            raise ValueError(f"line {lineno}: invalid function/interface/lmul/sample_id")
        if row["interface"] == "scalar" and row["lmul"] != "1":
            raise ValueError(f"line {lineno}: scalar interface requires lmul 1")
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
        fmt = B32 if function_sew(function) == 32 else B64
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
    fmt = B32 if function_sew(function) == 32 else B64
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
        pinned = profile == "unit"
        if pinned:
            if function not in UNIT:
                raise ValueError(f"profile unit has no repository-pinned header for {function}")
            name, count, digest, xname, zname, rname = UNIT[function]
        else:
            name, count, digest = function + ".h", None, None
            xname, zname, rname = "input_bits", ("second_bits" if function in BINARY else None), "reference_bits"
        path = Path(directory) / name
        if path not in cache:
            raw = path.read_bytes()
            actual = hashlib.sha256(raw).hexdigest()
            if digest is not None and actual != digest:
                raise ValueError(f"frozen header SHA mismatch: {path}; got {actual}")
            text = raw.decode("ascii")
            arrays = {}
            pattern = r"static const uint(?:32|64)_t\s+(\w+)\[[^\]]+\]\s*=\s*\{(.*?)\};"
            for match in re.finditer(pattern, text, re.S):
                arrays[match[1]] = [int(value, 16) for value in re.findall(r"0x([0-9a-fA-F]+)", match[2])]
            if count is None:
                try:
                    count = len(arrays[xname])
                except KeyError as exc:
                    raise ValueError(f"frozen header missing array {exc}") from exc
            cache[path] = (arrays, count)
            print(f"# oracle={path} sha256={actual}", file=sys.stderr)
        arrays, actual_count = cache[path]
        count = actual_count if count is None else count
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
    fmt = B32 if function_sew(function) == 32 else B64
    width = fmt.width // 4
    def bits(value):
        return "" if value is None else f"0x{value:0{width}x}"
    csv.writer(stream, lineterminator="\n").writerow((
        "REFERENCE_MISMATCH", function, interface, lmul, sample_id,
        status, bits(x), bits(z), bits(reference)))

# ---------------------------------------------------------------------------
# Shared true-ULP primitives used by the opt-in cell gate below: an f32/f64
# error measure E = |g - t| / S(t), a two-tier verdict from an MPFR enclosure,
# and the numeric-vs-semantic composition rule.  They are format-aware, so the
# legacy seven-function path is untouched.
# ---------------------------------------------------------------------------
HEX64 = re.compile(r"[0-9a-f]{64}")


def _ulp_spacing(value, fmt):
    """S(t): normal binade spacing, or the minimum subnormal elsewhere."""
    if value == 0 or value < fmt.minnormal:
        return fmt.minsubnormal
    return power2(floor_log2_fraction(value) - fmt.frac)


def _ulp_metrics(bounds, got, fmt):
    """Exact true-ULP L/U over an MPFR-enclosed truth interval.

    S_min/S_max are taken over the closed truth interval.  For an interval
    crossing zero S_min is the subnormal quantum; this is conservative and
    never invents a smaller error than the interval justifies.
    """
    lo, hi = bounds
    if lo > hi:
        raise RuntimeError("truth interval is inverted")
    if lo <= 0 <= hi:
        s_min = fmt.minsubnormal
        s_max = max(_ulp_spacing(abs(lo), fmt), _ulp_spacing(abs(hi), fmt))
    else:
        a, b = (lo, hi) if lo > 0 else (-hi, -lo)
        s_min, s_max = _ulp_spacing(a, fmt), _ulp_spacing(b, fmt)
    g = ieee_fraction(got, fmt)
    if lo <= g <= hi:
        d_min = Fraction(0)
    else:
        d_min = min(abs(g - lo), abs(g - hi))
    d_max = max(abs(g - lo), abs(g - hi))
    return d_min / s_max, d_max / s_min




def _tier_verdict(lower, upper, threshold):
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


def _gate_verdict(numeric, semantic):
    """Combine independent numeric and semantic outcomes for one threshold."""
    if semantic == "fail" or numeric == "fail":
        return "fail"
    if semantic == "unresolved" or numeric == "unresolved":
        return "unresolved"
    return "pass"



def _load_rows(path):
    path = Path(path)
    opener = gzip.open if path.suffix == ".gz" else open
    with opener(path, "rt", newline="", encoding="utf-8") as stream:
        reader = csv.DictReader(stream)
        rows = list(reader)
        return rows, tuple(reader.fieldnames or ())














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
        fmt = B32 if function_sew(function) == 32 else B64
        x, z, ref, got = rows["RNE"]
        kind = "corpus_C" if sample_id.startswith("C") else "semantic_S_unvalidated"
        if kind == "corpus_C":
            total = len(oracles[function][0])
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
            fmt = B32 if function_sew(scope[0]) == 32 else B64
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
    return directed_rne_bits(mpfr, function, first, second, fmt, precisions)


def directed_rne_bits(mpfr, function, first, second, fmt, precisions):
    """Resolve RNE bits only when a bound pair proves the same rounding."""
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



# ---------------------------------------------------------------------------
# Opt-in f32 VLA Nx cell gate (the registry's f32 cell families).
#
# Scope: one cell = (interface="Nx", LMUL in {1,2,4,8}, mask="unmasked").  The
# installed archive exports only `_ZGV{m}Nxv_<fn>`, so masked and fixed-N cells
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
# The MPFR entry point each judged name is bound to.  The f32 cell families are
# formats, not separate MPFR functions, so the truth is the registry's truth
# symbol for each name.
CELL_MPFR_SYMBOL = {name: TRUTH_SYMBOL[name] for name in CELL_FUNCTIONS}
CELL_BASELINE = ROLES['cell_baseline']
CELL_DIRECTED = ROLES['cell_directed']
CELL_HARD_GATE = REGISTRY_CELL_HARD_GATE
CELL_DIRECTED_FUNCTIONS = REGISTRY_CELL_DIRECTED_FUNCTIONS
CELL_LMULS = REGISTRY_CELL_LMULS
CELL_STATE_MODEL = dict(REGISTRY_CELL_STATE_MODEL)
CELL_SEMANTIC_MODEL = dict(REGISTRY_CELL_SEMANTIC_MODEL)
# The collector fixes the semantic probe grid for cell runs: single-value
# broadcast (so a call's aggregated fflags are attributable to one input) over
# all four entering-VL states.
CELL_SEMANTIC_MIXED = 1
CELL_SEMANTIC_IVS = 4
# The acceptance gate compares the first line of identity.txt verbatim across every
# source of one cell (MIXED_IDENTITY), so it identifies the measurement environment
# -- SDK, emulator SHA, reference model, DRAM, VLEN -- and never the candidate
# archive.  The archive hash belongs in the ELF_SHA256 line and in command.txt.
CELL_IDENTITY_RE = re.compile(r"^[^@]+@(?:[0-9a-fA-F]{40}|[0-9a-fA-F]{64})@[^@]+@[^@]+@vlen128$")
# 冻结的 f32 单格语料身份 (header, count, sha256) 与 x/ref 数组名来自注册表；
# 语料自带的 2-ULP 参考容差只是历史参考，MPFR RNE 真值门仍独立现算。
CELL_CORPUS = {name: tuple(spec) for name, spec in REGISTRY_CELL_CORPUS.items()}
CELL_CORPUS_ARRAYS = {name: tuple(spec)
                       for name, spec in REGISTRY_CELL_CORPUS_ARRAYS.items()}
# Corpus-shipped side files: only some functions ship a manifest and their own
# semantic table; the rest derive the manifest from the frozen header and take
# the semantic table from the frozen unit source (--semantics).
CELL_CORPUS_MANIFEST = dict(REGISTRY_CELL_CORPUS_MANIFEST)
CELL_CORPUS_SEMANTICS = dict(REGISTRY_CELL_CORPUS_SEMANTICS)
# Historical names for the baseline cell's corpus side files.
CELL_MANIFEST = REGISTRY_CELL_MANIFEST
CELL_SEMANTICS = REGISTRY_CELL_SEMANTICS
CELL_MANIFEST_FIELDS = ("index", "x_bits", "reference_bits", "segment", "expected_kind",
                        "active", "source")
CELL_COMPLETE_KEYS = ("run_role", "archive_sha256", "functions", "interfaces", "lmuls",
                      "samples", "max_instr", "guest_instructions", "exec_status",
                      "observer_sha256", "environment_sha256", "lanes_sha256",
                      "groups_sha256", "coverage_sha256")
CELL_LANE_FIELDS = ("function", "interface", "lmul", "sample_id", "frm", "x_bits",
                    "z_bits", "y_bits")
# 带 hard_gate 的 f32 单格 directed 表格；由 rounding_accuracy.py analyze 从
# UART 独立导出。
CELL_DIRECTED_FIELDS = ("function", "interface", "lmul", "tag", "case_id", "n",
                        "incoming_vl", "flags", "errno", "preset", "payload")
CELL_DIRECTED_PRESET = 24
CELL_DIRECTED_ERRNO = 89
# 与 tests/accuracy/rounding_accuracy.c 的 directed_named[] 严格一致的具名位型
# 和顺序；正式目标是 VLEN=128，因此每个 LMUL 的 n=4*lmul。
CELL_DIRECTED_NAMED = (
    ("pos_zero", 0x00000000), ("neg_zero", 0x80000000),
    ("pos_inf", 0x7F800000), ("neg_inf", 0xFF800000),
    ("qnan", 0x7FC00000), ("qnan_payload", 0x7FC00123), ("neg_qnan", 0xFFC00001),
    ("snan", 0x7F800001), ("snan_payload", 0x7F801234), ("neg_snan", 0xFF800123),
    ("one", 0x3F800000), ("neg_one", 0xBF800000),
    ("min_subnormal", 0x00000001), ("neg_min_subnormal", 0x80000001),
    ("max_subnormal", 0x007FFFFF), ("min_normal", 0x00800000),
    ("normal_two", 0x40000000), ("neg_normal_two", 0xC0000000),
    ("exp_below_overflow", 0x42B17217), ("exp_at_overflow", 0x42B17218),
    ("exp_of_max", 0x7F7FFFFF),
    ("exp_uf_low", 0xC2CFF1B4), ("exp_uf_high", 0xC2D00000),
    ("exp_min_normal_hi", 0xC2AEAC4F), ("exp_min_normal_lo", 0xC2AEAC50),
    ("exp_uf_zero", 0xC2CFF1B5),
    ("exp_b0_region", 0x42B00000), ("exp_neg_b0_region", 0xC2B00000))
CELL_DIRECTED_MIXED = ("mixed_named", "mixed_named_reverse")


def directed_contract_cases(lmul):
    """case_id -> (tag, expected x bits) fixed by the shared directed contract.

    every hard-gate cell function uses the same named bit patterns and per-LMUL
    length, so one frozen table in tests/accuracy/rounding_accuracy.c defines
    all of them.
    """
    n = 4 * lmul
    cases = [(tag, [bits] * n) for tag, bits in CELL_DIRECTED_NAMED]
    count = len(CELL_DIRECTED_NAMED)
    cases.append((CELL_DIRECTED_MIXED[0],
                  [CELL_DIRECTED_NAMED[i % count][1] for i in range(n)]))
    cases.append((CELL_DIRECTED_MIXED[1],
                  [CELL_DIRECTED_NAMED[count - 1 - (i % count)][1] for i in range(n)]))
    return n, cases
CELL_GROUP_FIELDS = ("function", "interface", "lmul", "frm", "kind", "group_id", "n",
                     "emitted", "incoming_vl", "frm_after", "flags", "errno")
CELL_DIRECTED_SUMMARY_FIELDS = (
    "directed_pass_1_0", "directed_fail_1_0", "directed_unresolved_1_0",
    "directed_ulp_1_0",
    "directed_pass_3_5", "directed_fail_3_5", "directed_unresolved_3_5",
    "directed_ulp_3_5")
CELL_SUMMARY_FIELDS = ("function", "interface", "lmul", "mask", "samples", "active",
                       "inactive", "state", "pass_1_0", "fail_1_0", "unresolved_1_0",
                       "ulp_1_0", "pass_3_5", "fail_3_5", "unresolved_3_5", "ulp_3_5",
                       "verdict") + CELL_DIRECTED_SUMMARY_FIELDS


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
    x_name, reference_name = CELL_CORPUS_ARRAYS[function]
    xs = _c_array(text, x_name, count)
    refs = _c_array(text, reference_name, count)
    manifest_name = CELL_CORPUS_MANIFEST.get(function)
    segments, kinds, active = [], [], []
    if manifest_name is None:
        # No side manifest is frozen for this corpus: derive the per-index
        # identity from the frozen inputs.  Every point is one frozen-corpus
        # sample; NaN/Inf inputs are inactive inputs, all finite ones active.
        segments = ["unit-corpus"] * count
        kinds = [ieee_kind(x, B32) for x in xs]
        active = [kind not in ("nan", "inf") for kind in kinds]
    else:
        manifest_path = directory / manifest_name
        if not manifest_path.is_file():
            raise ValueError("frozen accuracy corpus manifest is missing: " + str(manifest_path))
        rows, header = _load_rows(manifest_path)
        missing = [field for field in CELL_MANIFEST_FIELDS if field not in header]
        if missing:
            raise ValueError("accuracy manifest missing columns: " + ",".join(missing))
        if len(rows) != count:
            raise ValueError(f"accuracy manifest has {len(rows)} rows, expected {count}")
        for index, row in enumerate(rows):
            if int(row["index"]) != index:
                raise ValueError("accuracy manifest indexes are not contiguous")
            if (int(row["x_bits"], 16) != xs[index]
                    or int(row["reference_bits"], 16) != refs[index]):
                raise ValueError(f"accuracy manifest row {index} disagrees with the corpus header")
            if row["active"] not in ("0", "1"):
                raise ValueError(f"accuracy manifest row {index} has an invalid active flag")
            segments.append(row["segment"])
            kinds.append(row["expected_kind"])
            active.append(row["active"] == "1")
    return {"x": xs, "reference": refs, "segment": segments, "kind": kinds,
            "active": active, "count": count, "sha256": digest}


def _load_unit_semantics(source):
    """Frozen f32 semantic inputs of the legacy unit source (#if SINGLE table)."""
    path = Path(source)
    if not path.is_file():
        raise ValueError("frozen unit semantic source is missing: " + str(path))
    text = path.read_text(encoding="utf-8")
    match = re.search(r"#if SINGLE\nstatic const bits_t special\[\]=\{(.*?)\};",
                      text, re.S)
    if not match:
        raise ValueError("frozen unit semantic table was not found in " + str(source))
    pairs = []
    for token in match[1].replace("\n", "").split(","):
        token = token.strip()
        if not token:
            continue
        number = re.fullmatch(r"(0x[0-9a-fA-F]+|[0-9]+)[uUlL]*", token)
        if not number:
            raise ValueError("frozen unit semantic input is not an integer: " + token)
        pairs.append((int(number[1], 0), 0))
    if not pairs:
        raise ValueError("frozen unit semantic table is empty")
    return path, pairs


def load_cell_semantics(directory, function, source=None):
    name = CELL_CORPUS_SEMANTICS.get(function)
    if name is None:
        if not source:
            raise ValueError(f"{function}: the corpus ships no semantic table; "
                             "pass --semantics")
        return _load_unit_semantics(source)
    path = Path(directory) / name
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
    rows, header = _load_rows(path)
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


def check_cell_groups_digest(complete, path):
    """Bind --groups to the digest registered in the same capture's COMPLETE.csv."""
    registered = (complete.get("groups_sha256") or "").strip()
    if not registered:
        raise ValueError("COMPLETE.csv has no groups_sha256 to bind --groups")
    actual = digest_file(path)
    if actual != registered:
        raise ValueError("--groups SHA256 does not match COMPLETE.csv groups_sha256")
    return actual


def load_cell_directed(path, function=None):
    """Load and structurally validate the f32 directed hard-gate table.

    The table is produced by hard-gate cell captures; the baseline cell never
    writes one.
    When ``function`` is given, every row must name that same function.
    """
    rows, header = _load_rows(path)
    missing = [field for field in CELL_DIRECTED_FIELDS if field not in header]
    if missing:
        raise ValueError("directed.csv is missing columns: " + ",".join(missing))
    if not rows:
        raise ValueError("directed.csv has no rows (old collector binary?)")
    out = []
    for line, row in enumerate(rows, 2):
        if None in row or any(row.get(field) is None for field in CELL_DIRECTED_FIELDS):
            raise ValueError(f"directed.csv line {line}: malformed row")
        row_function = row["function"]
        if row_function not in CELL_DIRECTED_FUNCTIONS:
            raise ValueError(f"directed.csv line {line}: only hard-gate cell "
                             "functions are supported")
        if function is not None and row_function != function:
            raise ValueError(f"directed.csv line {line}: function {row_function!r} "
                             f"does not match {function!r}")
        interface = row["interface"]
        if interface != "Nx":
            raise ValueError(f"directed.csv line {line}: only Nx is supported")
        try:
            lmul = int(row["lmul"])
            case_id = int(row["case_id"])
            n = int(row["n"])
            incoming = int(row["incoming_vl"])
            flags = int(row["flags"])
            err = int(row["errno"])
            preset = int(row["preset"])
        except ValueError:
            raise ValueError(f"directed.csv line {line}: non-integer field") from None
        if lmul not in (1, 2, 4, 8):
            raise ValueError(f"directed.csv line {line}: invalid LMUL")
        if case_id < 0 or not 0 < n <= 512 or incoming != n:
            raise ValueError(f"directed.csv line {line}: invalid case/length/VL")
        if not 0 <= flags <= 31 or preset != CELL_DIRECTED_PRESET:
            raise ValueError(f"directed.csv line {line}: invalid flags/preset")
        payload = row["payload"]
        digits = 8
        if len(payload) != 2 * digits * n or not re.fullmatch(r"[0-9a-f]+", payload):
            raise ValueError(f"directed.csv line {line}: invalid payload")
        xs = [int(payload[i * 2 * digits:(i * 2 + 1) * digits], 16) for i in range(n)]
        ys = [int(payload[(i * 2 + 1) * digits:(i * 2 + 2) * digits], 16) for i in range(n)]
        out.append(dict(function=row_function, interface=interface, lmul=lmul,
                        tag=row["tag"], case_id=case_id, n=n, incoming_vl=incoming,
                        flags=flags, errno=err, preset=preset, x_bits=xs, y_bits=ys))
    return out


def load_cell_lanes(path, function, interfaces, lmuls, samples, total):
    rows, header = _load_rows(path)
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
            if row["sample_id"].startswith("S"):
                # Semantic probes are state evidence, not numeric gate lanes.
                continue
            raise ValueError(f"corpus lanes must be C<i>, got {row['sample_id']!r}")
        index = int(match[1])
        if index >= samples:
            raise ValueError(f"lanes file carries C{index} beyond --samples {samples}")
        if int(row["frm"]) != 0:
            continue  # only the RNE lane is judged
        if row["z_bits"]:
            raise ValueError("unary cell lanes must have an empty z_bits")
        key = (interface, lmul, index)
        if key in lanes:
            raise ValueError(f"duplicate judged lane for {interface}/m{lmul}/C{index}")
        lanes[key] = (int(row["x_bits"], 16), int(row["y_bits"], 16))
    expected = len(interfaces) * len(lmuls) * samples
    if len(lanes) != expected:
        raise ValueError(f"lanes file has {len(lanes)} judged rows, expected {expected}")
    return lanes


def cell_semantic_expect(x_bits, function=CELL_BASELINE):
    """Expected (invalid_flag, domain_errno) for one f32 semantic input.

    The baseline family (C99 cos-like): cos(+-Inf) is a domain error (EDOM and
    NV); a signaling NaN raises NV without EDOM; a quiet NaN and every finite
    input raise nothing.  The exp-like family: exp(+-Inf) is +Inf/+0 without
    NV, so only a signaling NaN raises NV, and the vector entry never sets
    errno (range errors are flag-only here).
    """
    kind = ieee_kind(x_bits, B32)
    if CELL_SEMANTIC_MODEL[function] == "exp":
        if kind == "nan":
            return not (x_bits & (1 << (B32.frac - 1))), False
        return False, False
    if kind == "inf":
        return True, True
    if kind == "nan":
        return not (x_bits & (1 << (B32.frac - 1))), False
    return False, False


def load_cell_state(path, function, semantics, interfaces, lmuls, samples, total,
                    mpfr=None, precisions=(), corpus_x=None):
    """Check frm restoration, errno and sticky-flag range against the C contract.

    Per-call evidence only: fflags aggregate over the whole call, so the
    single-value semantic probes (one input broadcast across every lane) gate
    the flag contract, while corpus groups that mix inputs report flags and
    errno as evidence. For hard-gate cell functions the Nx entry selects VLMAX
    internally even when the caller enters with vl=0, so both semantic and
    corpus groups are checked against the exact flag union of every lane
    (including replicated padding lanes), with errno required to stay at its
    caller value. The exp-like family needs the corpus x bits and MPFR
    precisions to classify its required flags; the log-like family needs only
    the corpus x bits because its flag set is closed-form. The baseline cell
    keeps the historical vl=0 evidence path.
    """
    rows, header = _load_rows(path)
    missing = [field for field in CELL_GROUP_FIELDS if field not in header]
    if missing:
        raise ValueError("groups file is missing columns: " + ",".join(missing))
    if CELL_STATE_MODEL[function] == "exp" and (mpfr is None or not precisions):
        raise ValueError(f"{function} state check requires MPFR precisions")
    nsem = len(semantics)
    counts = {"groups": 0, "state_fail": 0, "flag_fail": 0, "flag_evidence": 0,
              "errno_evidence": 0, "flag_unresolved": 0, "vl_contract": 0}
    problems = []
    flags_cache = {}

    def required_flags(x_bits):
        if x_bits not in flags_cache:
            if CELL_STATE_MODEL[function] == "log":
                flags_cache[x_bits] = _cell_log_required_flags(x_bits)
            else:
                flags_cache[x_bits] = _cell_required_flags(mpfr, x_bits, precisions)
        return flags_cache[x_bits]

    def check_call(flags, errno_value, xs, label):
        expected = 0
        unresolved = False
        for x_bits in xs:
            required = required_flags(x_bits)
            if required is None:
                unresolved = True
            else:
                expected |= required
        if unresolved:
            counts["flag_unresolved"] += 1
            problems.append(f"{label} flag class unresolved for flags {flags}")
        elif flags != expected:
            counts["flag_fail"] += 1
            problems.append(f"{label} flags {flags} expected {expected}")
        if errno_value != 0:
            counts["state_fail"] += 1
            problems.append(f"{label} errno {errno_value} expected 0")

    for row in rows:
        counts["groups"] += 1
        frm = int(row["frm"])
        after = int(row["frm_after"])
        flags = int(row["flags"])
        errno_value = int(row["errno"])
        if frm != 0 or after != 0 or not 0 <= flags <= 31:
            counts["state_fail"] += 1
            problems.append(f"{row['kind']}{row['group_id']}: frm {frm}->{after} "
                            f"flags {flags} errno {errno_value}")
            continue
        if row["kind"] == "C":
            if function not in CELL_HARD_GATE:
                # A baseline corpus group mixes up to a full vector of inputs, so
                # any lane may legitimately raise; record it as evidence, never
                # as a failure. This historical behaviour is unchanged.
                counts["flag_evidence"] += int(bool(flags))
                counts["errno_evidence"] += int(bool(errno_value))
                continue
            if corpus_x is None:
                raise ValueError(f"{function} corpus state check requires corpus x bits")
            group = int(row["group_id"])
            n = int(row["n"])
            emitted = int(row["emitted"])
            if not 0 <= group < samples or not 0 < n <= 4096:
                counts["state_fail"] += 1
                problems.append(f"corpus group {group}: invalid group/n {n}")
                continue
            if emitted != min(n, samples - group):
                counts["state_fail"] += 1
                problems.append(f"corpus group {group}: emitted {emitted} does not "
                                f"match n {n} and remaining samples")
            xs = []
            for lane in range(n):
                source = min(group + lane, samples - 1)
                index = gate_corpus_index(source, total, samples)
                if not 0 <= index < len(corpus_x):
                    counts["state_fail"] += 1
                    problems.append(f"corpus group {group}: lane {lane} maps to "
                                    f"index {index} outside corpus")
                    xs = []
                    break
                xs.append(corpus_x[index])
            if xs:
                check_call(flags, errno_value, xs,
                           f"corpus {group} (n={n})")
            continue
        if row["kind"] != "S":
            counts["state_fail"] += 1
            problems.append(f"unknown group kind {row['kind']!r} id {row['group_id']}")
            continue
        group = int(row["group_id"])
        if not 0 <= group < nsem * CELL_SEMANTIC_IVS:
            counts["state_fail"] += 1
            problems.append(f"semantic group id out of range: {group}")
            continue
        index = group // CELL_SEMANTIC_IVS
        entering = group % CELL_SEMANTIC_IVS
        x = semantics[index][0]
        if function in CELL_HARD_GATE:
            # The vector entry processes VLMAX lanes even when the caller enters
            # with vl=0, so the whole group's required flag union still applies.
            check_call(flags, errno_value, [x],
                       f"semantic {index} (0x{x:08x})")
            continue
        invalid = bool(flags & 16)
        if entering == 0:
            # The baseline cell's historical contract: vl=0 processes no
            # element, so no flag
            # and no errno may appear; mismatches stay separate vl evidence.
            if invalid or errno_value:
                counts["vl_contract"] += 1
                problems.append(f"semantic {index} (0x{x:08x}) entered with vl=0 "
                                f"but raised flags {flags} errno {errno_value}")
            continue
        want_nv, want_edom = cell_semantic_expect(x)
        if invalid != want_nv:
            counts["flag_fail"] += 1
            problems.append(f"semantic {index} (0x{x:08x}) NV={invalid} expected {want_nv}")
        if bool(errno_value) != want_edom or (
                errno_value and errno_value != getattr(errno_module, "EDOM", 33)):
            counts["state_fail"] += 1
            problems.append(f"semantic {index} (0x{x:08x}) errno {errno_value} "
                            f"expected {'EDOM' if want_edom else 0}")
    return counts, problems


# exp(+-0) is exactly 1, so the exp-like family's only finite-input special
# cases are the
# round-to-infinity overflow boundary and the tiny (underflow) region.  RNE
# rounds a positive value up to +Inf exactly when it is at or above the
# midpoint between FLT_MAX and 2**128 (the tie picks the even significand).
EXP_OVERFLOW_THRESHOLD = power2(B32.bias + 1) - power2(B32.bias - B32.frac - 1)
EXP_FLAG_INVALID = 16
EXP_FLAG_NX = 1
EXP_FLAG_UF = 2
EXP_FLAG_OF = 4


def _directed_bounds_state(mpfr, x_bits, precision):
    """One-precision enclosure: ('overflow'|'underflow'|'ok'|'unknown', lo, hi)."""
    bounds, _signs, status = mpfr.bounds(CELL_DIRECTED, x_bits, None, B32, precision)
    if status in ("mpfr_overflow", "extreme_large_guard"):
        # exp of any finite binary32 input is positive, so a huge result is a
        # target-format overflow; a tiny one is below the smallest subnormal.
        return "overflow", None, None
    if status in ("mpfr_underflow", "extreme_tiny_guard"):
        return "underflow", None, None
    if status != "ok":
        return "unknown", None, None
    return "ok", bounds[0], bounds[1]


def _directed_truth_state(mpfr, x_bits, precisions):
    """Classify a finite f32 exp input: overflow / underflow / not_overflow.

    Returns (state, lo, hi).  The enclosure is tightened through the precision
    ladder before the overflow boundary is called unresolved.
    """
    last = (None, None)
    for precision in precisions:
        state, lo, hi = _directed_bounds_state(mpfr, x_bits, precision)
        if state in ("overflow", "underflow"):
            return state, None, None
        if state != "ok":
            continue
        last = (lo, hi)
        if lo >= EXP_OVERFLOW_THRESHOLD:
            return "overflow", lo, hi
        if hi < EXP_OVERFLOW_THRESHOLD:
            return "not_overflow", lo, hi
    return "unresolved", last[0], last[1]


def _cell_required_flags(mpfr, x_bits, precisions):
    """Exact fflags mask a vector exp-like call must raise for one f32 input.

    RISC-V raises stale-free flags per call: quiet NaN, +-Inf, +-0 and an
    exactly representable result raise nothing; a signaling NaN raises NV; a
    finite inexact normal result raises NX; overflow raises OF|NX; a tiny
    inexact result raises UF|NX.  None means the input cannot be classified
    decisively at the configured precisions.
    """
    kind = ieee_kind(x_bits, B32)
    if kind == "nan":
        quiet = bool(x_bits & (1 << (B32.frac - 1)))
        return 0 if quiet else EXP_FLAG_INVALID
    if kind in ("inf", "zero"):
        return 0
    for precision in precisions:
        state, lo, hi = _directed_bounds_state(mpfr, x_bits, precision)
        if state == "overflow":
            return EXP_FLAG_OF | EXP_FLAG_NX
        if state == "underflow":
            return EXP_FLAG_UF | EXP_FLAG_NX
        if state != "ok":
            continue
        if lo >= EXP_OVERFLOW_THRESHOLD:
            return EXP_FLAG_OF | EXP_FLAG_NX
        if hi >= EXP_OVERFLOW_THRESHOLD:
            continue
        low, high = round_rne_bits(lo, B32), round_rne_bits(hi, B32)
        if low != high:
            # The enclosure straddles a rounding boundary: tighten first.
            continue
        if ieee_kind(low, B32) in ("zero", "subnormal"):
            return EXP_FLAG_UF | EXP_FLAG_NX
        return EXP_FLAG_NX
    return None


# RISC-V fflags bits used by the closed-form log-like state gate.
LOG_FLAG_NX = 1        # inexact
LOG_FLAG_DZ = 8        # divide by zero: log(+-0) = -Inf
LOG_FLAG_INVALID = 16  # invalid: negative input (including -Inf and signaling NaN)


def _cell_log_required_flags(x_bits):
    """Exact fflags mask a vector log-like call must raise for one f32 input.

    log is the natural logarithm.  log(1) is exactly +0 and raises nothing;
    log(+-0) is -Inf and raises DZ; a negative input -- -Inf or any negative
    finite value -- returns qNaN and raises NV; a signaling NaN raises NV; a
    quiet NaN and +Inf pass through silently.  Every other positive finite
    input is inexact and raises NX; binary32 log never overflows or underflows.
    """
    kind = ieee_kind(x_bits, B32)
    if kind == "nan":
        quiet = bool(x_bits & (1 << (B32.frac - 1)))
        return 0 if quiet else LOG_FLAG_INVALID
    if kind == "inf":
        return LOG_FLAG_INVALID if x_bits & B32.sign else 0
    if kind == "zero":
        return LOG_FLAG_DZ
    if x_bits & B32.sign:
        return LOG_FLAG_INVALID
    if x_bits == 0x3F800000:
        return 0
    return LOG_FLAG_NX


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
                      verdict_1_0=_gate_verdict(numeric10, semantic),
                      verdict_3_5=_gate_verdict(numeric35, semantic))
        return result

    if xkind in ("nan", "inf"):
        quiet = ykind == "nan" and bool(y_bits & (1 << (fmt.frac - 1)))
        if CELL_STATE_MODEL[function] == "exp" and xkind == "inf":
            # exp(+Inf) = +Inf and exp(-Inf) = +0, both without NV; the sign
            # of the result is the sign the mathematical limit fixes.
            negative_input = bool(x_bits & fmt.sign)
            if negative_input:
                ok = ykind == "zero" and not (y_bits & fmt.sign)
                return finish("n/a", "n/a", "pass" if ok else "fail",
                              "negative_inf_expected_positive_zero" if ok else
                              "negative_inf_output_not_positive_zero")
            ok = ykind == "inf" and not (y_bits & fmt.sign)
            return finish("n/a", "n/a", "pass" if ok else "fail",
                          "positive_inf_expected_positive_inf" if ok else
                          "positive_inf_output_not_positive_inf")
        if CELL_STATE_MODEL[function] == "log" and xkind == "inf":
            # log(+Inf) = +Inf without NV; log(-Inf) is a domain error that
            # returns qNaN and raises NV (the flag is checked separately).
            if x_bits & fmt.sign:
                ok = quiet
                return finish("n/a", "n/a", "pass" if ok else "fail",
                              "negative_inf_expected_qnan" if ok else
                              "negative_inf_output_not_qnan")
            ok = ykind == "inf" and not (y_bits & fmt.sign)
            return finish("n/a", "n/a", "pass" if ok else "fail",
                          "positive_inf_expected_positive_inf" if ok else
                          "positive_inf_output_not_positive_inf")
        return finish("n/a", "n/a", "pass" if quiet else "fail",
                      f"{xkind}_expected_qnan" if quiet else f"{xkind}_output_not_qnan")

    if xkind == "zero" and CELL_STATE_MODEL[function] == "log":
        # log(+-0) = -Inf for both zero signs; the DZ flag is checked from the
        # group state, the numeric tier is inapplicable.
        ok = ykind == "inf" and bool(y_bits & fmt.sign)
        return finish("n/a", "n/a", "pass" if ok else "fail",
                      "zero_input_expected_negative_inf" if ok else
                      "zero_input_output_not_negative_inf")

    if xkind == "zero":
        # cos/exp(+/-0) is exactly 1 in every rounding mode; the zero sign is
        # irrelevant to the result and is not a semantic failure.
        if ykind in ("normal", "subnormal", "zero"):
            error = abs(ieee_fraction(y_bits, fmt) - 1) / _ulp_spacing(Fraction(1), fmt)
            numeric10 = _tier_verdict(error, error, CELL_THRESHOLDS[0])
            numeric35 = _tier_verdict(error, error, CELL_THRESHOLDS[1])
            result.update(lower=error, upper=error, precision=0)
            exact = y_bits == 0x3F800000
            return finish(numeric10, numeric35, "pass" if exact else "fail",
                          "zero_input_exact_one" if exact else "zero_input_not_one")
        return finish("unresolved", "unresolved", "fail", "zero_input_nonfinite_output")

    if CELL_STATE_MODEL[function] == "log" and (x_bits & fmt.sign):
        # A negative finite input is a domain error: the result must be qNaN.
        # The NV flag is the state gate's responsibility, not the numeric tier.
        ok = ykind == "nan" and bool(y_bits & (1 << (fmt.frac - 1)))
        return finish("n/a", "n/a", "pass" if ok else "fail",
                      "negative_input_expected_qnan" if ok else
                      "negative_input_output_not_qnan")

    if CELL_STATE_MODEL[function] == "log" and x_bits == 0x3F800000:
        # log(1) is exactly +0 in every rounding mode; -0 is a sign failure.
        ok = y_bits == 0
        return finish("n/a", "n/a", "pass" if ok else "fail",
                      "one_input_exact_positive_zero" if ok else
                      "one_input_output_not_positive_zero")

    if CELL_STATE_MODEL[function] == "exp":
        # A finite exp-like input whose exact result rounds to infinity must return
        # +Inf.  Without this branch the generic finite-truth rule below would
        # reject every legitimate overflow lane.
        state, _lo, _hi = _directed_truth_state(mpfr, x_bits, precisions)
        if state == "overflow":
            # The exact result rounds to +Inf under RNE.
            ok = ykind == "inf" and not (y_bits & fmt.sign)
            return finish("n/a", "n/a", "pass" if ok else "fail",
                          "overflow_expected_positive_inf" if ok else
                          "overflow_output_not_positive_inf")
        if state == "underflow":
            # MPFR underflow here means the exact result is far below the
            # smallest binary32 subnormal, so RNE requires +0 exactly.
            ok = ykind == "zero" and not (y_bits & fmt.sign)
            return finish("n/a", "n/a", "pass" if ok else "fail",
                          "tiny_truth_expected_positive_zero" if ok else
                          "tiny_truth_output_not_positive_zero")
        if state == "unresolved":
            return finish("unresolved", "unresolved", "unresolved",
                          "overflow_class_unresolved")

    if ykind not in ("normal", "subnormal", "zero"):
        return finish("fail", "fail", "fail", "finite_truth_nonfinite_output")

    last = None
    for precision in precisions:
        bounds, _signs, status = mpfr.bounds(function, x_bits, None, fmt, precision)
        if status != "ok":
            last = (None, None, precision, "unresolved", "unresolved", "unresolved", status)
            continue
        try:
            lower, upper = _ulp_metrics(bounds, y_bits, fmt)
        except ValueError as exc:
            last = (None, None, precision, "unresolved", "unresolved", "unresolved", str(exc))
            continue
        numeric10 = _tier_verdict(lower, upper, CELL_THRESHOLDS[0])
        numeric35 = _tier_verdict(lower, upper, CELL_THRESHOLDS[1])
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


def judge_directed(rows, function, mpfr, precisions, lmuls=None):
    """Judge the f32 directed hard gate (hard-gate cell functions).

    Two independent decisions are kept apart:
    * structural state: preset NV|DZ preserved, errno=89 preserved, exact
      expected flag union, and special-value/semantic behaviour (NaN, Inf,
      zero, sign, negative-input qNaN, exact log(1)).  Any failure here is a
      hard gate failure.
    * numeric accuracy: each true-ULP tier (1.0 and 3.5) is counted and
      bounded separately; a 1.0 failure must never be reported as a 3.5
      failure or as a state failure.  Tier results are merged into the
      per-cell summary by the caller.
    """
    if function not in CELL_HARD_GATE:
        raise ValueError("directed hard gate only supports hard-gate cell functions")
    if lmuls is not None:
        expected_lmuls = {int(lmul) for lmul in lmuls}
        by_lmul = {}
        for row in rows:
            by_lmul.setdefault(row["lmul"], []).append(row)
        if set(by_lmul) != expected_lmuls:
            raise ValueError("directed.csv LMUL coverage does not match --lmuls")
        for lmul, group in by_lmul.items():
            n, cases = directed_contract_cases(lmul)
            if len(group) != len(cases):
                raise ValueError(f"directed.csv m{lmul}: incomplete case set")
            if {row["case_id"] for row in group} != set(range(len(cases))):
                raise ValueError(f"directed.csv m{lmul}: case ids are not the contract set")
            for row in group:
                want_tag, want_x = cases[row["case_id"]]
                if row["tag"] != want_tag:
                    raise ValueError(f"directed.csv m{lmul}/case {row['case_id']}: "
                                     f"tag must be {want_tag}")
                if row["n"] != n or row["incoming_vl"] != n:
                    raise ValueError(f"directed.csv m{lmul}: n/incoming_vl must be {n}")
                if row["x_bits"] != want_x:
                    raise ValueError(f"directed.csv m{lmul}/{want_tag}: input pattern "
                                     "or broadcast/mixed order deviates from the contract")
    counters = dict(rows=0, lanes=0, hard_fail=0, errno_fail=0, preset_fail=0,
                    flag_fail=0, flag_unresolved=0, semantic_fail=0,
                    semantic_unresolved=0)
    tier_stats = {}
    row_results, lane_results = [], []
    tier_names = CELL_THRESHOLD_NAMES
    for row in rows:
        counters["rows"] += 1
        lmul = row["lmul"]
        stats = tier_stats.setdefault(
            lmul, {name: dict(pass_=0, fail=0, unresolved=0, max_ulp=None)
                   for name in tier_names})
        row_hard = False
        row_reason = ""
        if row["preset"] != CELL_DIRECTED_PRESET:
            counters["preset_fail"] += 1
            counters["hard_fail"] += 1
            row_hard = True
            row_reason = "preset_not_NV|DZ"
        if row["errno"] != CELL_DIRECTED_ERRNO:
            counters["errno_fail"] += 1
            counters["hard_fail"] += 1
            row_hard = True
            row_reason = row_reason or "errno_not_preserved"
        expected_flags = CELL_DIRECTED_PRESET
        flag_unresolved = False
        for lane, (x, y) in enumerate(zip(row["x_bits"], row["y_bits"])):
            counters["lanes"] += 1
            if CELL_STATE_MODEL[function] == "log":
                required = _cell_log_required_flags(x)
            else:
                required = _cell_required_flags(mpfr, x, precisions)
            if required is None:
                counters["flag_unresolved"] += 1
                flag_unresolved = True
                for name in tier_names:
                    stats[name]["unresolved"] += 1
                lane_results.append(dict(case=row["tag"], lmul=lmul,
                                         case_id=row["case_id"], lane=lane,
                                         x_bits=f"{x:08x}", y_bits=f"{y:08x}",
                                         semantic="unresolved", numeric_1_0="unresolved",
                                         numeric_3_5="unresolved",
                                         verdict="unresolved",
                                         reason="flag_class_unresolved"))
                continue
            expected_flags |= required
            cert = certify_cell(mpfr, function, x, y, precisions)
            semantic = cert["semantic"]
            if semantic == "fail":
                counters["semantic_fail"] += 1
                counters["hard_fail"] += 1
                row_hard = True
                row_reason = row_reason or (cert["reason"] or "special_value_semantics")
            elif semantic == "unresolved":
                counters["semantic_unresolved"] += 1
            for name in tier_names:
                key = name.replace(".", "_")
                verdict = cert["verdict_" + key]
                bucket = stats[name]
                if verdict == "pass":
                    bucket["pass_"] += 1
                elif verdict == "fail":
                    bucket["fail"] += 1
                else:
                    bucket["unresolved"] += 1
                if cert["upper"] is not None:
                    value = float(cert["upper"])
                    if bucket["max_ulp"] is None or value > bucket["max_ulp"]:
                        bucket["max_ulp"] = value
            lane_results.append(dict(case=row["tag"], lmul=lmul,
                                     case_id=row["case_id"], lane=lane,
                                     x_bits=f"{x:08x}", y_bits=f"{y:08x}",
                                     semantic=semantic,
                                     numeric_1_0=cert["verdict_1_0"],
                                     numeric_3_5=cert["verdict_3_5"],
                                     verdict="fail" if semantic == "fail" else
                                             "unresolved" if semantic == "unresolved" else "pass",
                                     reason=cert["reason"] or ""))
        if not flag_unresolved and row["flags"] != expected_flags:
            counters["flag_fail"] += 1
            counters["hard_fail"] += 1
            row_hard = True
            row_reason = row_reason or "flags_not_preset_or_required"
        verdict = "fail" if row_hard else "pass"
        row_results.append(dict(tag=row["tag"], lmul=lmul, case_id=row["case_id"],
                                n=row["n"], incoming_vl=row["incoming_vl"],
                                flags=row["flags"], errno=row["errno"],
                                preset=row["preset"],
                                expected_flags="" if flag_unresolved else expected_flags,
                                verdict=verdict, reason=row_reason))
    if counters["hard_fail"]:
        status = "fail"
    elif counters["flag_unresolved"] or counters["semantic_unresolved"]:
        status = "unresolved"
    else:
        status = "pass"
    return status, counters, row_results, lane_results, tier_stats


def parse_cell_identity(text):
    """Validate SDK@EMU_SHA@REF@DRAM@vlen128 and split it into its five segments."""
    value = (text or "").strip()
    if not CELL_IDENTITY_RE.match(value):
        raise ValueError(
            "--identity must match SDK@EMU_SHA@REF@DRAM@vlen128, with the emulator SHA "
            "as 40 or 64 hex digits and the last segment exactly vlen128: %r" % text)
    sdk, emu_sha, refmodel, dram, vlen = value.split("@")
    return {"raw": value, "sdk": sdk, "emu_sha": emu_sha,
            "refmodel": refmodel, "dram": dram, "vlen": vlen}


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
            for field in CELL_DIRECTED_SUMMARY_FIELDS:
                cell[field] = "0.000000" if field.startswith("directed_ulp_") else 0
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


def cell_evidence(directory, summary, complete, lane_sha, source, refmodel, dram, command,
                  identity=None):
    directory = Path(directory)
    if directory.exists():
        raise ValueError("evidence directory must not exist: " + str(directory))
    directory.mkdir(parents=True)
    with (directory / "summary.tsv").open("w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
        writer.writerow(CELL_SUMMARY_FIELDS)
        for row in summary:
            writer.writerow([row[field] if field in row else
                             ("0.000000" if field.startswith("directed_ulp_") else 0)
                             for field in CELL_SUMMARY_FIELDS])
    archive = complete["archive_sha256"]
    if identity is None:
        # Historical default: the archive hash doubled as the second segment.
        first_line = "@".join((source, archive, refmodel, dram, "vlen128"))
        header = f"archive_sha256: {archive}\n"
    else:
        env = parse_cell_identity(identity) if isinstance(identity, str) else identity
        first_line = env["raw"]
        header = (f"SDK: {env['sdk']}\n"
                  f"EMU_SHA256: {env['emu_sha']}\n"
                  f"REFMODEL: {env['refmodel']}\n"
                  f"DRAM: {env['dram']}\n"
                  f"VLEN: {env['vlen']}\n"
                  f"ELF_SHA256: {archive}\n"
                  f"archive_sha256: {archive}\n")
    (directory / "identity.txt").write_text(
        first_line + "\n"
        + header
        + f"observer_sha256: {complete['observer_sha256']}\n"
        + f"environment_sha256: {complete['environment_sha256']}\n"
        + f"lanes_sha256: {lane_sha}\n"
        + ((f"directed_sha256: {complete['directed_sha256']}\n")
           if complete.get('directed_sha256') else "")
        + f"guest_instructions: {complete['guest_instructions']}\n"
        + f"instr_cap: {complete['max_instr']}\n"
        + f"exec_status: {complete['exec_status']}\n", encoding="utf-8")
    (directory / "command.txt").write_text(command.rstrip("\n") + "\n", encoding="utf-8")
    lines = []
    for name in ("summary.tsv", "identity.txt", "command.txt"):
        lines.append(f"{digest_file(directory / name)}  {name}")
    (directory / "SHA256SUMS").write_text("\n".join(lines) + "\n", encoding="utf-8")
    return first_line


def merge_directed_summary(summary, tier_stats):
    """Merge directed math tiers into the matching per-LMUL summary row.

    The 1.0 and 3.5 tiers are counted independently: a 1.0 miss does not
    become a 3.5 miss, and neither is turned into a structural state failure.
    Structural/errno/sticky/special-value failures remain in directed_status.
    """
    for cell in summary:
        lmul = int(cell["lmul"])
        stats = tier_stats.get(lmul)
        if stats is None:
            raise ValueError(f"directed.csv has no rows for m{lmul}")
        for name in CELL_THRESHOLD_NAMES:
            key = name.replace(".", "_")
            bucket = stats[name]
            cell["directed_pass_" + key] = bucket["pass_"]
            cell["directed_fail_" + key] = bucket["fail"]
            cell["directed_unresolved_" + key] = bucket["unresolved"]
            cell["directed_ulp_" + key] = (f"{bucket['max_ulp']:.6f}"
                                           if bucket["max_ulp"] is not None else "0.000000")
        def count(field):
            value = cell.get(field, 0)
            return int(value) if value not in ("", None) else 0

        tier_fail = any(count("fail_" + name.replace(".", "_"))
                        or count("directed_fail_" + name.replace(".", "_"))
                        for name in CELL_THRESHOLD_NAMES)
        tier_unresolved = any(count("unresolved_" + name.replace(".", "_"))
                              or count("directed_unresolved_" + name.replace(".", "_"))
                              for name in CELL_THRESHOLD_NAMES)
        cell["verdict"] = "fail" if tier_fail else "unresolved" if tier_unresolved else "pass"
    return summary


def cell_main(argv):
    parser = argparse.ArgumentParser(
        description="Strict f32 VLA Nx dual-threshold (1.0/3.5 true-ULP) cell gate.")
    parser.add_argument("lanes", help="lanes CSV or .csv.gz produced by rounding_accuracy.py analyze")
    parser.add_argument("--cell-gate", action="store_true", required=True)
    parser.add_argument("--complete", required=True, help="collector COMPLETE.csv")
    parser.add_argument("--oracle-dir", required=True, help="frozen accuracy corpus directory")
    parser.add_argument("--semantics",
                        help="frozen semantic-input source for a corpus that ships no "
                             "semantic table (hard-gate cells: tests/unit/batch01_unit.c)")
    parser.add_argument("--groups", help="collector groups.csv.gz for state/flags evidence")
    parser.add_argument("--functions", default=CELL_BASELINE,
                        help="judged f32 function; one per run")
    parser.add_argument("--interfaces", default="Nx")
    parser.add_argument("--lmuls", required=True, help="judged LMULs, e.g. 1 or 1,2,4,8")
    parser.add_argument("--samples", type=int, required=True)
    parser.add_argument("--max-ulp", default="1.0,3.5",
                        help="the two true-ULP thresholds, judged from the same lanes")
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path,
                        help="also write the summary.tsv/identity.txt/command.txt/SHA256SUMS package")
    parser.add_argument("--source", default="glibc",
                        help="source name used in the evidence directory name")
    parser.add_argument("--identity", default=None,
                        help="environment five-segment identity "
                             "SDK@EMU_SHA@REF@DRAM@vlen128 written as identity.txt's first "
                             "line; it must agree with --refmodel/--dram when those are given")
    parser.add_argument("--refmodel", default=None,
                        help="reference-model segment (default nemu+mpfr, or the identity's "
                             "third segment)")
    parser.add_argument("--dram", default=None,
                        help="DRAM segment (default nodram, or the identity's fourth segment)")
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
        env = parse_cell_identity(args.identity) if args.identity is not None else None
        if env is None:
            refmodel = "nemu+mpfr" if args.refmodel is None else args.refmodel
            dram = "nodram" if args.dram is None else args.dram
        else:
            refmodel, dram = env["refmodel"], env["dram"]
            if args.refmodel is not None and args.refmodel != refmodel:
                raise ValueError("--refmodel %r disagrees with the identity's reference "
                                 "model %r" % (args.refmodel, refmodel))
            if args.dram is not None and args.dram != dram:
                raise ValueError("--dram %r disagrees with the identity's DRAM segment %r"
                                 % (args.dram, dram))
        functions = parse_selection(args.functions, CELL_FUNCTIONS, "functions")
        if len(functions) != 1:
            raise ValueError("the cell gate judges one function per run")
        function = functions[0]
        if function in CELL_HARD_GATE and not args.groups:
            raise ValueError(f"{function} cell gate requires --groups; a not_checked capture "
                             "cannot provide the formal state verdict")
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
        semantics_path, semantics = load_cell_semantics(args.oracle_dir, function,
                                                       args.semantics)
        complete = load_cell_complete(args.complete, lane_sha, function, interfaces,
                                     lmuls, args.samples)
        lanes = load_cell_lanes(args.lanes, function, interfaces, lmuls, args.samples,
                                corpus["count"])
        mpfr = MPFR(args.mpfr_library)
        directed = None
        if function in CELL_HARD_GATE:
            # 带 hard_gate 的单格运行必须携带 directed 证据；旧采集 ELF 会被拒收。
            directed_sha = complete.get("directed_sha256")
            if not directed_sha:
                raise ValueError(f"{function} cell run lacks directed hard-gate evidence "
                                 "(old collector ELF?): COMPLETE.csv has no directed_sha256")
            directed_path = Path(args.complete).resolve().parent / "directed.csv"
            if not directed_path.is_file():
                raise ValueError(f"{function} cell run lacks directed.csv beside COMPLETE.csv")
            if digest_file(directed_path) != directed_sha:
                raise ValueError("directed.csv SHA256 does not match COMPLETE.csv")
            directed = load_cell_directed(directed_path, function)
        elif function == CELL_BASELINE and "directed_sha256" in complete:
            raise ValueError("baseline cell run unexpectedly carries directed evidence")
        state = None
        if args.groups:
            check_cell_groups_digest(complete, args.groups)
            state, problems = load_cell_state(args.groups, function, semantics, interfaces,
                                              lmuls, args.samples, corpus["count"],
                                              mpfr=mpfr, precisions=precisions,
                                              corpus_x=corpus["x"])
            for line in problems[:20]:
                print("# state " + line, file=sys.stderr)
        else:
            problems = []
            print("# no --groups: frm/flags/errno state evidence is not gated", file=sys.stderr)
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
        if function in CELL_HARD_GATE and not args.groups:
            raise ValueError(f"{function} cell gate requires --groups; a not_checked capture "
                             "cannot provide the formal state verdict")
        state_status = "not_checked"
        if state is not None:
            # frm restoration, errno and the per-class flag contract are gated.
            # Hard-gate cells check the exact flag union for every lane even
            # when the caller enters with vl=0; the baseline cell keeps its
            # historical vl_contract evidence path.
            state_status = "pass" if (state["state_fail"] == 0
                                      and state["flag_fail"] == 0
                                      and state["flag_unresolved"] == 0) else "fail"
            with (args.out_dir / "state-check.tsv").open("w", newline="", encoding="utf-8") as stream:
                writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
                writer.writerow(("check", "count"))
                for key in ("groups", "state_fail", "flag_fail", "flag_evidence",
                            "errno_evidence", "flag_unresolved", "vl_contract"):
                    writer.writerow((key, state[key]))
                writer.writerow(("status", state_status))
        directed_status = "not_checked"
        directed_counts = None
        if directed is not None:
            directed_status, directed_counts, directed_rows, directed_lanes, directed_tiers = judge_directed(
                directed, function, mpfr, precisions, lmuls=lmuls)
            with (args.out_dir / "directed-check.tsv").open("w", newline="", encoding="utf-8") as stream:
                writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
                writer.writerow(("check", "count"))
                for key in ("rows", "lanes", "hard_fail", "semantic_fail",
                            "semantic_unresolved", "flag_fail", "flag_unresolved",
                            "errno_fail", "preset_fail"):
                    writer.writerow((key, directed_counts[key]))
                writer.writerow(("status", directed_status))
            fields = ("tag", "lmul", "case_id", "n", "incoming_vl", "flags", "errno",
                      "expected_flags", "preset", "verdict", "reason")
            with (args.out_dir / "directed-check.csv").open("w", newline="", encoding="utf-8") as stream:
                writer = csv.DictWriter(stream, fieldnames=fields, lineterminator="\n")
                writer.writeheader()
                for row in directed_rows:
                    writer.writerow({field: row[field] for field in fields})
            fields = ("case", "lmul", "case_id", "lane", "x_bits", "y_bits",
                      "semantic", "numeric_1_0", "numeric_3_5", "verdict", "reason")
            with (args.out_dir / "directed-per-lane.csv").open("w", newline="", encoding="utf-8") as stream:
                writer = csv.DictWriter(stream, fieldnames=fields, lineterminator="\n")
                writer.writeheader()
                for row in directed_lanes:
                    writer.writerow({field: row[field] for field in fields})
        if directed is not None:
            merge_directed_summary(summary, directed_tiers)
        for row in summary:
            row["state"] = state_status
        with (args.out_dir / "summary.tsv").open("w", newline="", encoding="utf-8") as stream:
            writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
            writer.writerow(CELL_SUMMARY_FIELDS)
            for row in summary:
                writer.writerow([row[field] for field in CELL_SUMMARY_FIELDS])
        failed = [row for row in summary if row["verdict"] != "pass"]
        narrative = (f"# cells={len(summary)} failed_or_unresolved={len(failed)} "
                     f"state={state_status} directed={directed_status} "
                     f"thresholds={','.join(CELL_THRESHOLD_NAMES)} "
                     f"(both judged from the same lanes)")
        if directed_counts is not None:
            narrative += (f" directed_rows={directed_counts['rows']}"
                          f" directed_lanes={directed_counts['lanes']}"
                          f" hard_fail={directed_counts['hard_fail']}"
                          f" semantic_fail={directed_counts['semantic_fail']}"
                          f" flag_fail={directed_counts['flag_fail']}"
                          f" errno_fail={directed_counts['errno_fail']}"
                          f" unresolved={directed_counts['flag_unresolved'] + directed_counts['semantic_unresolved']}")
        if state is not None and state["vl_contract"]:
            narrative += (f" vl_contract={state['vl_contract']}"
                          f" (vl=0 probes raise: the Nx entries select VLMAX internally;"
                          f" every judged cell enters with vl=VLMAX)")
        print(narrative, file=sys.stderr)
        ok = (not failed and state_status in ("pass", "not_checked")
              and directed_status in ("pass", "not_checked"))
        if args.evidence_dir is not None:
            identity = cell_evidence(args.evidence_dir, summary, complete, lane_sha,
                                     args.source, refmodel, dram, args.command,
                                     identity=None if env is None else env["raw"])
            print(f"# evidence={args.evidence_dir} identity={identity}", file=sys.stderr)
        if not ok:
            return 1
        return 0
    except (ValueError, OSError, RuntimeError, AttributeError) as exc:
        print(f"cell_gate: {exc}", file=sys.stderr)
        return 1

def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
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
    parser.add_argument("--interfaces", default="Nx,array",
                        help="expected interfaces, Nx,array; scalar with --scalar")
    parser.add_argument("--lmuls", default="1,2", help="expected LMULs, 1,2; scalar implies 1")
    parser.add_argument("--scalar", action="store_true",
                        help="judge the scalar_strict capture: interface=scalar, lmul=1, cell functions allowed")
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
        if any(function in CELL_FUNCTIONS for function in functions) and not args.scalar:
            raise ValueError(f"{'/'.join(CELL_FUNCTIONS)} are judged by --cell-gate, "
                             "not by the legacy nine-column analyzer")
        if args.scalar:
            interfaces = parse_selection(
                "scalar" if args.interfaces == "Nx,array" else args.interfaces,
                ("scalar",), "interfaces")
            lmuls = parse_selection(
                "1" if args.lmuls == "1,2" else args.lmuls, ("1",), "LMULs")
        else:
            interfaces = parse_selection(args.interfaces, ("Nx", "array"), "interfaces")
            lmuls = parse_selection(args.lmuls, ("1", "2"), "LMULs")
        oracles = load_oracles(args.oracle_dir, args.profile, functions)
        totals = {function: len(oracles[function][0]) for function in functions}
        threshold = None
        if gate_mode:
            threshold = Fraction(args.max_ulp)
            if threshold < 0:
                raise ValueError("--max-ulp must be non-negative")
            if args.samples <= 0:
                raise ValueError("--samples must be positive")
            for function in functions:
                if args.samples > totals[function]:
                    raise ValueError(f"--samples {args.samples} exceeds frozen total "
                                     f"{totals[function]} for {function}")
            expected = {(f, interface, lmul): args.samples
                        for f in functions for interface in interfaces for lmul in lmuls}
        else:
            expected = {(f, interface, lmul): totals[f]
                        for f in functions for interface in interfaces for lmul in lmuls}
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
                    fmt = B32 if function_sew(key[0]) == 32 else B64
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
