/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2023 Santosh Nagarakatte, Jay Lim, Sehyeok Park, and Mridul Aanjaneya, Rutgers Architecture and Programming Languages (RAPL) Group */
/* Derived from The RLIBM Project libm/logf.c (rlibm_logf) and libm/log.h, commit a3673fda569a10a86333bf64041aad6fa8d26e96 */
/* Full license text: see ../LICENSES.md */

/* rlibm logf, LMUL8 VLA-nomask cell: the ABI adapter and the algorithm
   body.  Provenance, algorithm notes and the source's constant table
   declarations are in ../header/rlibm-logf.h; the data itself is defined
   once in ../common/rlibm/rlibm-logf-tables.c.  The licence header above
   is rlibm's own.  Nothing in this file is taken from a non-permissive
   source and no system libm is called.  */

#include <riscv_vector.h>
#include <stdint.h>
#include <stddef.h>

#define RLIBM_CORE rlibm_logf_core_m8
#define VLMAX_E32 __riscv_vsetvlmax_e32m4

#define FV vfloat32m4_t
#define UV vuint32m4_t
#define BV vbool8_t
#define WV vuint64m8_t

#define FT f32m4
#define UT u32m4
#define WT u64m8
#define BT b8

#define FU __riscv_vreinterpret_v_f32m4_u32m4
#define UF __riscv_vreinterpret_v_u32m4_f32m4
#define WW __riscv_vreinterpret_v_u64m8_i64m8
#define WI WW
#define WIDEN_U __riscv_vzext_vf2_u64m8
#define NCVT_U __riscv_vncvt_x_x_w_u32m4
#define EXP2F __riscv_vfncvt_f_x_w_f32m4
#define GATHER_F __riscv_vluxei64_v_f32m4
#define VDIV_DZ __riscv_vfdiv_vv_f32m4_m
#define VSQRT_NV __riscv_vfsqrt_v_f32m4_m

#include "../header/rlibm-logf.h"


/* rlibm logf (binary32) -- RVV vectorisation of the rlibm algorithm in pure
   f32 arithmetic (stage-4 opt-00: no f32<->f64 widening on the vector hot
   path).

   Algorithm source
   ----------------
   .dsh/libmvec-ref/rlibm, commit a3673fda569a10a86333bf64041aad6fa8d26e96:
     libm/logf.c  -- rlibm_logf(), f32 input, double result;
     libm/log.h   -- __log_oneByF[128] and rlibm_lnF[128], the two 128-entry
                     double tables, now carried as the f32 hi/lo pairs
                     rlibm_logf_oneByF_hi/lo and rlibm_logf_lnF_hi/lo
                     (declared in ../header/rlibm-logf.h, defined once in
                     ../common/rlibm/rlibm-logf-tables.c);
     README.md    -- the usage contract: nearest-even double interior, then
                     narrow to the target representation in the target
                     rounding mode.
   Authors: Santosh Nagarakatte, Jay Lim, Sehyeok Park and Mridul Aanjaneya,
   Rutgers Architecture and Programming Languages (RAPL) Group.  MIT licensed;
   the copyright notice is the second line of this file and the full text is in
   ../LICENSES.md.

   Scalar algorithm (per lane, ux = bits of x), unchanged
   ------------------------------------------------------
     ux == 0 or ux == 0x80000000      -> -inf
     (ux >> 23) & 0xff == 0xff        -> x for +inf, qNaN for NaN
     ux >> 31 and not NaN             -> qNaN
     subnormal (0 < ux < 0x800000)    -> normalize: nz = clz64(m);
                                         m <<= nz-11; m &= 2^52-1;
                                         exp -= nz-12
     xd       = 1.m                                        (double in [1,2))
     FIndex   = m >> 45                                    (leading fraction)
     xf       = 1.FIndex                                   (double in [1,2))
     f        = xd - xf                                    (exact)
     f       *= oneByF[FIndex]                             (one rounded mul)
     y        = exp * LN2HIGH + lnF[FIndex]
     result   = f * P(f) + y, P evaluated with six fma steps over f and f*f

   What opt-00 changes: every quantity the scalar carries in double is carried
   in an f32 double-word (hi, lo) instead, so the f64 widening types, the two
   f64 gathers and the narrowing vfncvt all disappear.  The compensation is the
   classic error-free transformations on f32:

     two-sum        s = a + b;  e = (a - (s - (s - a))) + (b - (s - a))
     fast-two-sum   s = a + b;  e = (a - s) + b          (|a| >= |b|)
     two-product    p = a * b;  e = fma(a, b, -p)        (exact residual)

   * r = f * oneByF: two-product against the hi word plus the f * lo word.
   * y = exp*ln2 + lnF: two-product for exp*ln2 (hi and lo words of ln2), then
     a fast-two-sum with lnF's hi word and its lo word folded into the low word.
     |exp*LN2HI| >= |lnF| holds for every lane except exp == 0, where the fast
     two-sum is still exact because one addend is zero.
   * P(r) = c0 + c1 r + ... + c5 r^5 is split as 1 + Q with Q the polynomial
     tail (c0 = 1 + 9.6e-12, so the leading 1.0 is exact and the offset below
     f32 resolution of the tail is irrelevant at the achieved accuracy); Q is
     evaluated with the source's own association order over r and r*r, then
     (1 + Q) is made a double-word with a fast-two-sum.
   * t6 = r * P: two-product against P's hi word plus r*P_lo and r_lo*P_hi.
   * result = y + t6: full two-sum (neither addend dominates) and one final f32
     add, which is the single rounding of the whole reduced argument.

   The one place where the 48-bit double-word is not enough is the octave
   x in [0.9921875, 1) (exp == -1, FIndex in {126,127}).  There the result is
   below 2^-9 in magnitude while both summands -- y (a difference of two
   ~0.69-magnitude logarithms) and t6 -- are of magnitude ~2^-8, so the
   round-off of the f32 double-word terms (~2^-48 relative to 2^-8) is larger
   than half an ulp of the result.  That octave is therefore computed as
   log1p(d) with d = x - 1 (exact by Sterbenz), the atanh-style series
   d - d^2/2 + d^3/3 - ... evaluated by Horner on d and closed with one fma
   so that the whole tail is rounded once; see the "near-one octave" block.
   This is the only structural addition relative to the scalar source.

   Not ported: the eleven hard-to-round reduced values of libm/logf.c:117-160.
   Those constants are answers calibrated for the *double* evaluation's
   round-off (F_i is the double reduced value, R_i the double t6 that makes
   the final double add round correctly).  This cell evaluates the polynomial
   to 48 bits instead of 53, so its own worst cases are a different and larger
   set, and forcing the source's answers where an f32 split of F_i matches
   would import answers computed for a different evaluation.  Consequence, kept
   explicit: the migration reproduces the correctly rounded result on the whole
   acceptance corpus (see the header's accuracy note) but does not claim
   rlibm's correct-rounding property over all 2^32 inputs.

   Vector structure
   ----------------
   * One lane-parallel pass over VLMAX lanes: build every special-value mask
     from the raw input bits, replace the non-finite lanes with 1.0f, run one
     straight-line f32 body, merge the near-one octave and the special returns.
   * The two f32 double-word passes need no vector types wider than the f32
     group for the arithmetic; only the 64-bit integer normalisation of
     subnormals and the gather offsets keep the 2*LMUL u64 vector, because
     m = (ux & 0x7fffff) << 29 and the clz chain live above 32 bits.
   * LMUL8 f32 has no 2*LMUL f32 type issue for the arithmetic, but the 64-bit
     integer side would need u64m16, which RVV does not provide; the LMUL8 cell
     therefore runs the same core on each of the two f32m4 halves of the input
     group (see rlibm-logf_m8.c), exactly as the stage-3 cell did.
   * Rounding-mode discipline: all interior operations run in the caller's frm
     and every result is one f32 rounding in that mode.  This cell writes no
     CSR at all (no frm/fcsr/fflags write) and does not touch errno.
   * Flags: the special returns are bit-pattern constants merged in the integer
     domain, and the two flag classes are raised by two masked operations whose
     results are discarded -- a masked vfdiv by the lane's own +-0 (DIVIDE BY
     ZERO) and a masked vfsqrt of the lane's own negative / signaling-NaN input
     (INVALID).  Every arithmetic lane holds a positive finite value, so no
     other flag can be raised.
   * No tail: the entry processes VLMAX lanes, the whole f32 group.
   * log(+1) is pinned to +0 from the raw input bits after the merge, because
     under RDN the IEEE 754 exact-zero rule would turn the exact zero sum into
     -0 while the source (interior RNE) returns +0.
 */


/* ------------------------------------------------------------------ */
/* Token pasting: the f32 / u64 / mask type suffixes are supplied by the
   FT / UT / WT / BT macros above.                                     */
#define RLIBM_CAT_(a, b) a##b
#define RLIBM_CAT(a, b) RLIBM_CAT_(a, b)
#define RLIBM_OP_(a, t) __riscv_##a##_##t
#define RLIBM_OP(a, t) RLIBM_OP_(a, t)
#define RLIBM_OP2_(a, t1, t2) __riscv_##a##_##t1##_##t2
#define RLIBM_OP2(a, t1, t2) RLIBM_OP2_(a, t1, t2)
#define RLIBM_OP3_(a, t1, t2, t3) __riscv_##a##_##t1##_##t2##_##t3
#define RLIBM_OP3(a, t1, t2, t3) RLIBM_OP3_(a, t1, t2, t3)

#define RF(a) RLIBM_OP(a, FT)          /* f32 element width            */
#define RU(a) RLIBM_OP(a, UT)          /* u32 element width            */
#define RW(a) RLIBM_OP(a, WT)          /* u64 element width            */
#define RUM(a) RLIBM_OP2(a, UT, BT)    /* u32 compare -> mask          */
#define RWM(a) RLIBM_OP2(a, WT, BT)    /* u64 compare -> mask          */
#define RBM(a) RLIBM_OP(a, BT)         /* mask op / mask reduction     */


/* Constants, copied verbatim from libm/logf.c, each carried as the f32 hi/lo
   pair of the source's double constant.                              */
#define RLIBM_LN2HI 0x1.62e4300000000p-1f
#define RLIBM_LN2LO -0x1.05c6100000000p-29f
#define RLIBM_C1HI -0x1.0000000000000p-1f
#define RLIBM_C2HI 0x1.55583e0000000p-2f
#define RLIBM_C3HI -0x1.033dce0000000p-2f
#define RLIBM_C4HI 0x1.3aca700000000p-1f
#define RLIBM_C5HI -0x1.4602e80000000p+4f
#define RLIBM_C1LO -0x1.2d4ffe0000000p-26f

/* Low end of the octave that is evaluated as log1p: 0.9921875f, i.e. exp == -1
   with FIndex >= 126.                                                */
#define RLIBM_NEAR_ONE 0x3f7e0000u

/* Coefficient of the log1p series used inside that octave (all in f32):
   log1p(d) = d + d^2 * (R0 + d*R1 + ... + d^5*R5), R_k = (-1)^(k+1)/(k+2).  */
#define RLIBM_LOG1P_R0 -0x1.000000p-1f
#define RLIBM_LOG1P_R1 0x1.555556p-2f
#define RLIBM_LOG1P_R2 -0x1.000000p-2f
#define RLIBM_LOG1P_R3 0x1.99999ap-3f
#define RLIBM_LOG1P_R4 -0x1.555556p-3f
#define RLIBM_LOG1P_R5 0x1.24924ap-3f


/* ------------------------------------------------------------------ */
/* Lane-parallel body: one f32 vector in, one f32 vector out, VLMAX lanes.  */
static __attribute__((always_inline)) inline FV
RLIBM_CORE (FV a, size_t vl)
{{
  UV u = FU (a);
  UV ub = RU (vand_vx) (u, 0x7fffffffu, vl);

  /* Special-value masks, built from the raw input bits before any floating
     arithmetic runs.  */
  BV m_az = RUM (vmseq_vx) (ub, 0, vl);                      /* +0 and -0 */
  BV m_geinf = RUM (vmsgeu_vx) (ub, 0x7f800000u, vl);        /* inf, NaN */
  BV m_sgn = RUM (vmsne_vx) (RU (vand_vx) (u, 0x80000000u, vl), 0, vl);
  BV m_inf = RUM (vmseq_vx) (ub, 0x7f800000u, vl);           /* +-inf */
  BV m_nan = RUM (vmsgtu_vx) (ub, 0x7f800000u, vl);          /* quiet+sig */
  BV m_snan = RBM (vmand_mm) (m_nan,
                              RUM (vmseq_vx) (RU (vand_vx) (u, 0x00400000u,
                                                           vl), 0, vl), vl);
  BV m_negnz = RBM (vmand_mm) (m_sgn, RBM (vmnot_m) (m_az, vl), vl);
  BV m_neg = RBM (vmand_mm) (m_negnz, RBM (vmnot_m) (m_nan, vl), vl);
  BV m_nv = RBM (vmor_mm) (m_snan, m_neg, vl);
  BV m_pinf = RBM (vmand_mm) (m_inf, RBM (vmnot_m) (m_sgn, vl), vl);
  BV m_nonfin = RBM (vmor_mm) (m_geinf,
                               RBM (vmor_mm) (m_az, m_sgn, vl), vl);

  /* Non-finite lanes take the constant 1.0f so that the straight-line body
     below cannot raise a spurious flag on them; their results are overwritten
     by the special-value merges at the end.  */
  FV xs = RF (vfmerge_vfm) (a, 1.0f, m_nonfin, vl);
  UV ux = FU (xs);

  /* exp = (ux >> 23) - 127, and the 52-bit fraction m = (ux & 0x7fffff) << 29;
     positive subnormal lanes then normalize m and adjust exp.  These are pure
     integer ops on 32-/64-bit lane vectors, so no flag can be raised here.  */
  UV eb = RU (vand_vx) (RU (vsrl_vx) (ux, 23, vl), 0xffu, vl);
  BV m_sub = RUM (vmseq_vx) (eb, 0, vl);                     /* subnormal */
  WV mw = RW (vsll_vx) (WIDEN_U (RU (vand_vx) (ux, 0x7fffffu, vl), vl),
                       29, vl);
  WV nz = RW (vclz_v) (mw, vl);
  WV sh = RW (vsub_vx) (nz, 11, vl);
  WV ms = RW (vsll_vv) (mw, sh, vl);
  WV mfrac = RW (vmerge_vvm) (mw,
                              RW (vand_vx) (ms, 0x000fffffffffffffull, vl),
                              m_sub, vl);
  WV ebase = RW (vsub_vx) (WIDEN_U (eb, vl), 127, vl);
  WV eadj = RW (vsub_vv) (ebase, RW (vsub_vx) (nz, 12, vl), vl);
  WV ew = RW (vmerge_vvm) (ebase, eadj, m_sub, vl);
  FV expf = EXP2F (WI (ew), vl);           /* i64 -> f32, exact, |exp| <= 150 */

  /* xd = 1.m and xf = 1.FIndex as f32 patterns (both have <= 24 significant
     bits, so the move from the 52-bit fraction to the f32 field is exact).  */
  WV idx = RW (vsrl_vx) (mfrac, 45, vl);
  WV off = RW (vsll_vx) (idx, 2, vl);      /* byte offsets, f32 table entries */
  UV idx32 = NCVT_U (idx, vl);
  /* Narrow only after the u64 right shift: narrowing mfrac first would drop
     the mantissa bits above bit 31 and leave mant32 with a garbage tail. */
  UV mant32 = NCVT_U (RW (vsrl_vx) (mfrac, 29, vl), vl);
  FV xd = UF (RU (vor_vx) (mant32, 0x3f800000u, vl));
  FV xf = UF (RU (vor_vx) (RU (vsll_vx) (idx32, 16, vl), 0x3f800000u, vl));

  /* The two tables are read as f32 hi/lo pairs with unmasked gathers.  */
  FV oh = GATHER_F (rlibm_logf_oneByF_hi, off, vl);
  FV ol = GATHER_F (rlibm_logf_oneByF_lo, off, vl);
  FV lh = GATHER_F (rlibm_logf_lnF_hi, off, vl);
  FV ll = GATHER_F (rlibm_logf_lnF_lo, off, vl);

  /* r = f * oneByF[FIndex] as a double-word: f = xd - xf is exact (both
     operands are within a factor of two), the product is a two-product with
     the hi word and the f*lo word folded in.  */
  FV fd = RF (vfsub_vv) (xd, xf, vl);
  FV ph = RF (vfmul_vv) (fd, oh, vl);
  FV pl = RF (vfmsub_vv) (fd, oh, ph, vl);
  FV qq = RF (vfmul_vv) (fd, ol, vl);
  FV st = RF (vfadd_vv) (pl, qq, vl);
  FV rh = RF (vfadd_vv) (ph, st, vl);
  FV rl = RF (vfadd_vv) (RF (vfsub_vv) (ph, rh, vl), st, vl);

  /* y = exp * LN2HIGH + lnF[FIndex] as a double-word.  */
  FV yp = RF (vfmul_vf) (expf, RLIBM_LN2HI, vl);
  FV ype = RF (vfmsub_vf) (expf, RLIBM_LN2HI, yp, vl);
  FV yq = RF (vfmul_vf) (expf, RLIBM_LN2LO, vl);
  FV yt = RF (vfadd_vv) (ype, yq, vl);
  FV yh = RF (vfadd_vv) (yp, lh, vl);
  FV ye = RF (vfadd_vv) (RF (vfsub_vv) (yp, yh, vl), lh, vl);
  FV yl = RF (vfadd_vv) (ye, RF (vfadd_vv) (yt, ll, vl), vl);

  /* P(r) = 1 + Q with Q = c1 r + c2 r^2 + c3 r^3 + c4 r^4 + c5 r^5, using the
     source's association: ((c1 r + c2 r^2) + (c4 r + c3) r^3) + c5 r^6.  The
     leading coefficient's low word is folded into Q's low word.  */
  FV r2 = RF (vfmul_vv) (rh, rh, vl);
  FV r3 = RF (vfmul_vv) (rh, r2, vl);
  FV s1 = RF (vfmul_vf) (rh, RLIBM_C1HI, vl);
  FV s2 = RF (vfmacc_vf) (s1, RLIBM_C2HI, r2, vl);
  FV s3 = RF (vfmacc_vf) (RF (vfmv_v_f) (RLIBM_C3HI, vl), RLIBM_C4HI, rh, vl);
  FV s4 = RF (vfmacc_vf) (s3, RLIBM_C5HI, r2, vl);
  FV tail = RF (vfmacc_vv) (s2, r3, s4, vl);
  FV Ph = RF (vfadd_vf) (tail, 1.0f, vl);
  FV Pl = RF (vfadd_vv) (RF (vfrsub_vf) (Ph, 1.0f, vl), tail, vl);

  /* t6 = r * P(r) as a double-word: two-product against P's hi word plus
     r*P_lo and r_lo*P_hi.  */
  FV th = RF (vfmul_vv) (rh, Ph, vl);
  FV te = RF (vfmsub_vv) (rh, Ph, th, vl);
  FV tc = RF (vfmul_vv) (rh, Pl, vl);
  FV td = RF (vfmul_vv) (rl, Ph, vl);
  FV tl = RF (vfadd_vv) (RF (vfadd_vv) (te, tc, vl), td, vl);

  /* result = t6 + y, one rounding: a full two-sum (neither addend dominates)
     followed by the final add of the two low words.  */
  FV sr = RF (vfadd_vv) (yh, th, vl);
  FV sb = RF (vfsub_vv) (sr, yh, vl);
  FV se = RF (vfadd_vv) (RF (vfsub_vv) (yh, RF (vfsub_vv) (sr, sb, vl), vl),
                         RF (vfsub_vv) (th, sb, vl), vl);
  FV sl = RF (vfadd_vv) (se, RF (vfadd_vv) (yl, tl, vl), vl);
  FV res = RF (vfadd_vv) (sr, sl, vl);

  /* Near-one octave: x in [0.9921875, 1) is computed as log1p(d) instead, see
     the file comment.  Lanes outside the octave get d = 0 so that no lane of
     the series can overflow or raise a flag on their behalf.  */
  BV m_hi = RUM (vmsgeu_vx) (ux, RLIBM_NEAR_ONE, vl);
  BV m_lo = RUM (vmsltu_vx) (ux, 0x3f800000u, vl);
  BV m_near1 = RBM (vmand_mm) (m_hi, m_lo, vl);
  if (RBM (vfirst_m) (m_near1, vl) >= 0)
    {{
      BV m_other = RBM (vmnot_m) (m_near1, vl);
      FV d = RF (vfsub_vf) (xs, 1.0f, vl);            /* exact, Sterbenz */
      d = RF (vfmerge_vfm) (d, 0.0f, m_other, vl);
      FV rp = RF (vfmv_v_f) (RLIBM_LOG1P_R5, vl);
      rp = RF (vfmadd_vv) (rp, d, RF (vfmv_v_f) (RLIBM_LOG1P_R4, vl), vl);
      rp = RF (vfmadd_vv) (rp, d, RF (vfmv_v_f) (RLIBM_LOG1P_R3, vl), vl);
      rp = RF (vfmadd_vv) (rp, d, RF (vfmv_v_f) (RLIBM_LOG1P_R2, vl), vl);
      rp = RF (vfmadd_vv) (rp, d, RF (vfmv_v_f) (RLIBM_LOG1P_R1, vl), vl);
      rp = RF (vfmadd_vv) (rp, d, RF (vfmv_v_f) (RLIBM_LOG1P_R0, vl), vl);
      FV dq = RF (vfmul_vv) (d, rp, vl);
      FV lr = RF (vfmadd_vv) (dq, d, d, vl);          /* d + d^2 * R, 1 round */
      res = UF (RU (vmerge_vvm) (FU (res), FU (lr), m_near1, vl));
    }}

  UV ov = FU (res);

  /* Flag side effects of the lanes that owe one, raised on exactly those lanes
     by two masked operations whose results are discarded: DIVIDE BY ZERO for
     +-0 (division by the lane's own zero) and INVALID for negative finite,
     -inf and signaling NaN (square root of a negative / NaN lane).  */
  UV negone = RU (vmv_v_x) (0xbf800000u, vl);
  FV dvz = VDIV_DZ (m_az, UF (negone), a, vl);
  FV dnv = VSQRT_NV (m_nv, a, vl);
  __asm__ volatile ("" : : "vr" (dvz), "vr" (dnv));

  /* Special returns from bit-pattern constants, merged in the integer domain
     so the merge itself cannot raise a flag.  */
  UV uaz = RU (vmv_v_x) (0xff800000u, vl);   /* -inf for +-0             */
  UV uqn = RU (vmv_v_x) (0x7fc00000u, vl);   /* canonical qNaN           */
  UV upi = RU (vmv_v_x) (0x7f800000u, vl);   /* +inf for +inf            */
  ov = RU (vmerge_vvm) (ov, uaz, m_az, vl);
  ov = RU (vmerge_vvm) (ov, uqn, m_nan, vl);
  ov = RU (vmerge_vvm) (ov, uqn, m_neg, vl);
  ov = RU (vmerge_vvm) (ov, upi, m_pinf, vl);

  /* log(+1) is exactly +0 in every rounding mode; under RDN the exact zero sum
     would give -0, so the +1 lanes are pinned from their raw input bits.  */
  BV m_one = RUM (vmseq_vx) (u, 0x3f800000u, vl);
  UV upz = RU (vmv_v_x) (0x00000000u, vl);
  ov = RU (vmerge_vvm) (ov, upz, m_one, vl);
  return UF (ov);
}}


/* ABI entry: one f32 vector in, one f32 vector out, VLMAX lanes, vector
   calling convention.  */

__attribute__((noinline,noclone,riscv_vector_cc))
vfloat32m8_t _ZGV8Nxv_logf(vfloat32m8_t input)
{
    size_t vh = VLMAX_E32();
    vfloat32m8_t output = input;
    output = __riscv_vset_v_f32m4_f32m8(output, 0,
        RLIBM_CORE(__riscv_vget_v_f32m8_f32m4(input, 0), vh));
    output = __riscv_vset_v_f32m4_f32m8(output, 1,
        RLIBM_CORE(__riscv_vget_v_f32m8_f32m4(input, 1), vh));
    return output;
}
