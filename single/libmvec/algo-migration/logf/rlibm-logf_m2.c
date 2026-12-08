/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2023 Santosh Nagarakatte, Jay Lim, Sehyeok Park, and Mridul Aanjaneya, Rutgers Architecture and Programming Languages (RAPL) Group */
/* Derived from The RLIBM Project libm/logf.c (rlibm_logf) and libm/log.h, commit a3673fda569a10a86333bf64041aad6fa8d26e96 */
/* Full license text: see ../LICENSES.md */

/* rlibm logf, LMUL2 VLA-nomask cell: the ABI adapter and the algorithm body.
   Provenance, algorithm notes and the source's constant table declarations are
   in ../header/rlibm-logf.h; the data itself is defined once in
   ../common/rlibm/rlibm-logf-tables.c.  The licence header above is rlibm's
   own.  Nothing in this file is taken from a non-permissive source and no
   system libm is called.  */

#include <riscv_vector.h>
#include <stdint.h>
#include <stddef.h>

#define RLIBM_CORE rlibm_logf_core_m2
#define VLMAX_E32 __riscv_vsetvlmax_e32m2

#define FV vfloat32m2_t
#define UV vuint32m2_t
#define BV vbool16_t
#define DV vfloat64m4_t
#define WV vuint64m4_t
#define IV vint64m4_t

#define FT f32m2
#define UT u32m2
#define DT f64m4
#define WT u64m4
#define IT i64m4
#define BT b16

#define FU __riscv_vreinterpret_v_f32m2_u32m2
#define UF __riscv_vreinterpret_v_u32m2_f32m2
#define DF __riscv_vreinterpret_v_f64m4_u64m4
#define DU __riscv_vreinterpret_v_u64m4_f64m4
#define NARROW_F __riscv_vfncvt_f_f_w_f32m2
#define WIDEN_U __riscv_vzext_vf2_u64m4
#define I2D __riscv_vfcvt_f_x_v_f64m4
#define WI __riscv_vreinterpret_v_u64m4_i64m4
#define GATHER __riscv_vluxei64_v_f64m4
#define VDIV_DZ __riscv_vfdiv_vv_f32m2_m
#define VSQRT_NV __riscv_vfsqrt_v_f32m2_m

#include "../header/rlibm-logf.h"

/* rlibm logf (binary32) -- RVV vectorisation of the rlibm correctly-rounded
   scalar algorithm.

   Algorithm source
   ----------------
   .dsh/libmvec-ref/rlibm, commit a3673fda569a10a86333bf64041aad6fa8d26e96:
     libm/logf.c  -- rlibm_logf(), f32 input, double result;
     libm/log.h   -- __log_oneByF[128] and rlibm_lnF[128], the two 128-entry
                     double tables, now rlibm_logf_oneByF / rlibm_logf_lnF
                     (declared in ../header/rlibm-logf.h, defined once in
                     ../common/rlibm/rlibm-logf-tables.c);
     README.md    -- the usage contract: nearest-even double interior, then
                     narrow to the target representation in the target
                     rounding mode.
   Authors: Santosh Nagarakatte, Jay Lim, Sehyeok Park and Mridul Aanjaneya,
   Rutgers Architecture and Programming Languages (RAPL) Group.  MIT licensed;
   the copyright notice is the second line of this file and the full text is in
   ../LICENSES.md.

   Scalar algorithm (per lane, ux = bits of x)
   -------------------------------------------
     ux == 0 or ux == 0x80000000      -> -inf
     (ux >> 23) & 0xff == 0xff        -> x for +inf, x (NaN) for NaN
     ux >> 31 and not NaN             -> qNaN
     subnormal (0 < ux < 0x800000)    -> normalize: nz = clz64(m);
                                         m <<= nz-11; m &= 2^52-1;
                                         exp -= nz-12
     m        = (ux & 0x7fffff) << 29                      (52-bit fraction)
     exp      = (ux >> 23) - 127
     xd       = 1.m                    (double in [1,2))
     FIndex   = m >> 45                (seven leading fraction bits)
     xf       = 1.FIndex               (double in [1,2))
     f        = xd - xf                (exact)
     f       *= oneByF[FIndex]         (one rounded multiply: f/F)
     y        = exp * LN2HIGH + lnF[FIndex]
     eleven hard-to-round f values     -> return <constant> + y
     otherwise                        -> f * P(f) + y, P evaluated with six
                                         fma steps over f and f*f
   The scalar returns a double; the target representation is produced by the
   caller's narrowing conversion.

   Vector structure
   ----------------
   * f64 intermediates are the RVV widening type of the f32 LMUL: LMUL1 f32 ->
     f64m2, LMUL2 -> f64m4, LMUL4 -> f64m8.  LMUL8 f32 would need f64m16,
     which RVV does not provide, so the LMUL8 cell runs the same core on each of
     the two f32m4 halves of the input group (see rlibm-logf_m8.c).
   * One lane-parallel pass: build every special-value mask from the raw input
     bits, replace the non-finite lanes with 1.0f, then run one straight-line
     f64 body (exponent extraction, subnormal normalization, the two table
     gathers, the reduction, the polynomial) and narrow once with vfncvt.
   * The eleven hard-to-round reduced values are selected per lane with
     vmfeq.vf/vfmerge, exactly as the scalar if-chain does (the constants are
     bit-exact, so no arithmetic result changes and no rounding is skipped that
     could alter an observable result).  The whole chain sits behind the range
     test "r's unbiased exponent in [-11,-8]", which is where all eleven values
     live, so the common path pays one integer range test.
   * Rounding-mode discipline: the interior arithmetic runs in the caller's
     frm and the single narrowing vfncvt rounds in the caller's frm, which is
     rlibm's "nearest-even interior, narrow in the target mode" contract for
     callers that are in RNE -- the mode the accuracy gate certifies.  This
     cell never writes frm/fcsr (no CSR write at all): for a non-RNE caller the
     interior f64 steps round in that mode as well, which is documented in
     ../header/rlibm-logf.h as the one deliberate deviation from the scalar
     reference's fesetround-then-narrow usage.
   * Flags: the source's special returns leave the flag state to the caller.
     The vector ABI contract instead requires the IEEE flag union of the lanes,
     so the special values are returned from bit-pattern constants while the
     flags are raised by two masked operations on exactly the lanes that owe
     them: a masked vfdiv by the lane's own +-0 (DIVIDE BY ZERO) and a masked
     vfsqrt of the lane's own negative / signaling-NaN input (INVALID).  Both
     results are discarded -- only their flag side effects are wanted.
   * No tail: the entry processes VLMAX lanes, the whole f32 group, and the f64
     widening types have exactly that many lanes (2 * LMUL * VLMAX / 2).
*/

/* ------------------------------------------------------------------ */
/* Token pasting: the f32 / f64 / u64 / mask type suffixes are supplied by the
   FT / UT / DT / WT / IT / BT macros above.                           */
#define RLIBM_CAT_(a, b) a##b
#define RLIBM_CAT(a, b) RLIBM_CAT_(a, b)
#define RLIBM_OP_(a, t) __riscv_##a##_##t
#define RLIBM_OP(a, t) RLIBM_OP_(a, t)
#define RLIBM_OP2_(a, t1, t2) __riscv_##a##_##t1##_##t2
#define RLIBM_OP2(a, t1, t2) RLIBM_OP2_(a, t1, t2)

#define RF(a) RLIBM_OP(a, FT)          /* f32 element width            */
#define RD(a) RLIBM_OP(a, DT)          /* f64 element width            */
#define RU(a) RLIBM_OP(a, UT)          /* u32 element width            */
#define RW(a) RLIBM_OP(a, WT)          /* u64 element width            */
#define RI(a) RLIBM_OP(a, IT)          /* i64 element width            */
#define RUM(a) RLIBM_OP2(a, UT, BT)    /* u32 compare -> mask          */
#define RWM(a) RLIBM_OP2(a, WT, BT)    /* u64 compare -> mask          */
#define RDM(a) RLIBM_OP2(a, DT, BT)    /* f64 compare -> mask          */
#define RBM(a) RLIBM_OP(a, BT)         /* mask op / mask reduction     */

/* Constants, copied verbatim from libm/logf.c.                        */
#define RLIBM_LN2HIGH 0x1.62e42fefa39efp-1
#define RLIBM_C0 0x1.000000000a8d2p+0
#define RLIBM_C1 -0x1.00000096a7feap-1
#define RLIBM_C2 0x1.55583de8775bep-2
#define RLIBM_C3 -0x1.033dcd77e7462p-2
#define RLIBM_C4 0x1.3aca6f043b6fcp-1
#define RLIBM_C5 -0x1.4602e8829cb5fp+4

/* The eleven hard-to-round reduced values f and the constants the scalar
   source returns for them, in source order (libm/logf.c:117-160).  */
#define RLIBM_F00 0x1.7096969696969p-11
#define RLIBM_R00 0x1.707567c76c101p-11
#define RLIBM_F01 0x1.67f6db6db6db7p-10
#define RLIBM_R01 0x1.67b7a57462001p-10
#define RLIBM_F02 0x1.d6f7e432f7e44p-10
#define RLIBM_R02 0x1.d68bb6f7c2101p-10
#define RLIBM_F03 0x1.23624dd2f1aap-9
#define RLIBM_R03 0x1.230f831236001p-9
#define RLIBM_F04 0x1.57497b425ed09p-9
#define RLIBM_R04 0x1.56d6991a2a001p-9
#define RLIBM_F05 0x1.e8a1fd1b7af01p-9
#define RLIBM_R05 0x1.e7b9668c44001p-9
#define RLIBM_F06 0x1.3155555555555p-8
#define RLIBM_R06 0x1.309fcf6433001p-8
#define RLIBM_F07 0x1.9c0a2c145828bp-8
#define RLIBM_R07 0x1.9abff5d8ca001p-8
#define RLIBM_F08 0x1.bab0df6b0df6bp-9
#define RLIBM_R08 0x1.b9f1e20cc6801p-9
#define RLIBM_F09 0x1.fbd2361d2361ep-10
#define RLIBM_R09 0x1.fb54746534001p-10
#define RLIBM_F10 0x1.f9fcp-8
#define RLIBM_R10 0x1.f80a850000001p-8

/* All eleven reduced values lie in [2^-11, 2^-8): unbiased exponent field
   1012..1015, so "e - 1012 <= 3" is the per-lane pre-test of the chain.  */
#define RLIBM_F_EXP_LO 1012u

/* ------------------------------------------------------------------ */
/* Per-lane select of one hard-to-round return constant: replaces v with repl
   where the reduced value r equals c, the exact equivalent of the scalar
   source's "if (f == c) return repl + y" branch.  */
static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _sel_r) (DV r, double c, DV v, double repl, size_t vl)
{
  BV hit = RDM (vmfeq_vf) (r, c, vl);
  return RD (vfmerge_vfm) (v, repl, hit, vl);
}

/* ------------------------------------------------------------------ */
/* Lane-parallel body: one f32 vector in, one f32 vector out, VLMAX lanes.  */
static __attribute__((always_inline)) inline FV
RLIBM_CORE (FV a, size_t vl)
{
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
  DV dexp = I2D (WI (ew), vl);

  /* xd = 1.m, xf = 1.FIndex, f = xd - xf (exact), f *= oneByF[FIndex].  */
  WV idx = RW (vsrl_vx) (mfrac, 45, vl);
  WV off = RW (vsll_vx) (idx, 3, vl);
  DV xd = DU (RW (vor_vx) (mfrac, 0x3ff0000000000000ull, vl));
  DV xf = DU (RW (vor_vx) (RW (vsll_vx) (idx, 45, vl),
                           0x3ff0000000000000ull, vl));
  DV fdif = RD (vfsub_vv) (xd, xf, vl);
  DV onef = GATHER (rlibm_logf_oneByF, off, vl);
  DV red = RD (vfmul_vv) (fdif, onef, vl);

  /* y = exp * LN2HIGH + lnF[FIndex]; the source writes it as one expression,
     which the vector body keeps as one fused multiply-add.  */
  DV lnf = GATHER (rlibm_logf_lnF, off, vl);
  DV y = RD (vfmadd_vf) (dexp, RLIBM_LN2HIGH, lnf, vl);

  /* P(f) = ((c1*f + c0) + c2*f^2) + ((c4*f + c3) + c5*f^2) * f^3, six fma
     steps over red and red*red in the source's order (libm/logf.c:164-171).  */
  DV r2 = RD (vfmul_vv) (red, red, vl);
  DV r3 = RD (vfmul_vv) (red, r2, vl);
  DV t1 = RD (vfmadd_vf) (red, RLIBM_C1, RD (vfmv_v_f) (RLIBM_C0, vl), vl);
  DV t2 = RD (vfmadd_vf) (r2, RLIBM_C2, t1, vl);
  DV t3 = RD (vfmadd_vf) (red, RLIBM_C4, RD (vfmv_v_f) (RLIBM_C3, vl), vl);
  DV t4 = RD (vfmadd_vf) (r2, RLIBM_C5, t3, vl);
  DV t5 = RD (vfmadd_vv) (t4, r3, t2, vl);
  DV t6 = RD (vfmul_vv) (red, t5, vl);

  /* The eleven hard-to-round reduced values: replace t6 by the source's
     constant where red matches, guarded by the exponent range of all eleven.  */
  WV rb = RW (vand_vx) (RW (vsrl_vx) (DF (red), 52, vl), 0x7ffu, vl);
  BV inm = RWM (vmsleu_vx) (RW (vsub_vx) (rb, RLIBM_F_EXP_LO, vl), 3, vl);
  if (RBM (vfirst_m) (inm, vl) >= 0)
    {
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F00, t6, RLIBM_R00, vl);
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F01, t6, RLIBM_R01, vl);
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F02, t6, RLIBM_R02, vl);
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F03, t6, RLIBM_R03, vl);
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F04, t6, RLIBM_R04, vl);
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F05, t6, RLIBM_R05, vl);
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F06, t6, RLIBM_R06, vl);
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F07, t6, RLIBM_R07, vl);
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F08, t6, RLIBM_R08, vl);
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F09, t6, RLIBM_R09, vl);
      t6 = RLIBM_CAT (RLIBM_CORE, _sel_r) (red, RLIBM_F10, t6, RLIBM_R10, vl);
    }

  /* temp6 + y, then the single narrowing in the caller's rounding mode.  */
  DV acc = RD (vfadd_vv) (t6, y, vl);
  UV ov = FU (NARROW_F (acc, vl));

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

  /* log(+1) is exactly +0 in every rounding mode.  The source reaches it by an
     RNE-internal exact zero sum (libm/logf.c:103 xd - xf, then :172 temp6 + y);
     under RDN the IEEE 754 exact-zero rule turns that sum into -0, and this
     migration may not write frm, so the +1 lanes are pinned to +0 from their
     raw input bits after narrowing (integer-domain merge: no CSR write, no
     added flag, and the RNE result stays bit-identical).  */
  BV m_one = RUM (vmseq_vx) (u, 0x3f800000u, vl);
  UV upz = RU (vmv_v_x) (0x00000000u, vl);
  ov = RU (vmerge_vvm) (ov, upz, m_one, vl);
  return UF (ov);
}

/* ABI entry: one f32 vector in, one f32 vector out, VLMAX lanes, vector
   calling convention.  */
__attribute__((noinline,noclone,riscv_vector_cc))
FV _ZGV2Nxv_logf(FV input)
{
    return RLIBM_CORE(input, VLMAX_E32());
}
