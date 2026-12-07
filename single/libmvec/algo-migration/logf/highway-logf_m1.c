/* SPDX-License-Identifier: Apache-2.0 OR BSD-3-Clause */
/* Copyright (C) 2020 Google LLC */
/* Derived from google/highway @ c7e9bed0ac0506357007d52d2eae0f3880ab19d6, hwy/contrib/math/math-inl.h */
/* Full license text: see ../LICENSES.md */

/* highway logf, LMUL1 VLA-nomask cell: one self-contained implementation of
   the Highway binary32 natural logarithm.  This translation unit defines
   exactly one external symbol, the unmasked scalable-VLA vector-PCS entry
   _ZGV1Nxv_logf; there is no length argument and the body takes its own
   vsetvlmax and computes every lane. */

/* Algorithm source
   ----------------
   google/highway @ c7e9bed0ac0506357007d52d2eae0f3880ab19d6,
   hwy/contrib/math/math-inl.h:
     impl::LogImpl<float>::Log2p1NoSubnormal, LogPoly, impl::Log<D, V, true>,
     Log<D, V>.
   Copyright 2020 Google LLC.  Upstream math-inl.h is dual-licensed, so its
   two SPDX declarations mean Apache-2.0 OR BSD-3-Clause, at your choice; this
   port and the supplements below are distributed under either of those terms,
   at your choice.  The reduction upstream cites at :1241 is musl log.c, which
   is MIT-licensed (Copyright (C) 2005-2020 Rich Felker, et al.): that MIT
   attribution and notice are retained in header/highway-logf.h.  Provenance
   and the license summary live in algo-migration/LICENSES.md.

   Upstream scalar algorithm, ported unchanged
   -------------------------------------------
     if x < kMinNormal:  x *= kScale (2^25);  exp_scale = -25   else exp_scale = 0
     exp_bits = bitcast(int32, x) + (0x3F800000 - 0x3F3504F3)
     exp      = float((exp_bits >> 23) - 0x7F + exp_scale)
     y        = bitcast(float, (exp_bits & 0x7FFFFF) + 0x3F3504F3)
     ym1      = y - 1
     z        = ym1 / (y + 1)
     lp       = LogPoly(z)
     return MulSub(exp, kLn2Hi,
                   Sub(MulSub(z, Sub(ym1, lp), Mul(exp, kLn2Lo)), ym1))
   with LogPoly(z) = MulAdd(MulAdd(k2, z4, k0), z2,
                            Mul(MulAdd(k3, z4, k1), z4)),
   z2 = z*z, z4 = z2*z2, and the float constants
     kLn2Hi = 0.69313812256f       kLn2Lo = 9.0580006145e-6f
     kMinNormal = 1.175494351e-38f kScale  = 3.355443200e+7f
     kMagic = 0x3F3504F3           kExpMagicDiff = 0x4AFB0D
     kExpScale = -25               kManMask = 0x7FFFFF
     kLowerBits = 0x00000000       k0..k3 = 0.66666662693f, 0.40000972152f,
                                            0.28498786688f, 0.24279078841f
   The coefficients live in the one shared table of this source
   (common/highway/highway-logf-tables.c, declared in
   ../header/highway-logf.h); every other constant is a literal of this cell.
   MulAdd in the upstream source is one fused multiply-add, so this port maps
   it to vfmacc (one rounding); MulSub is one fused multiply-subtract and maps
   to vfmsac, whose first operand is the value that is subtracted.  Div is one
   vfdiv.  Every other step is a plain add/sub/mul, exactly as above.

   Upstream documents "Max Error: ULP = 4" and "Valid Range:
   float32(0, +FLT_MAX]"; it has no special-value branch, so it leaves the
   behaviour of x <= 0, Inf and NaN undefined.  This port keeps the arithmetic
   bit-for-bit and adds the special-value contract below at the same
   single-rounding operation order.

   State contract (acceptance spec §5 and the cell gate)
   -----------------------------------------------------
   * No CSR is written: the entry never touches frm, fflags or any other
     state register, so the caller's frm is preserved by construction and the
     computation rounds with the caller's mode (the precision harness runs
     RNE, which is the mode upstream's float arithmetic assumes).
   * errno is never written; there is no libm call and no errno store.
   * Sticky flags are exactly the required set, lane by lane:
       +-0            -> -Inf and the divide-by-zero flag (DZ)
       negative finite -> quiet NaN and the invalid flag (NV)
       -Inf           -> quiet NaN and NV
       +Inf           -> +Inf and no flag
       qNaN           -> quiet NaN and no flag
       sNaN           -> quiet NaN and NV
       positive finite, x == 1 -> +0 and no flag (every step is exact)
       positive finite, x != 1 -> the rounded result and the inexact flag (NX)
     NX is not raised by a probe: it comes from the final fused rounding,
     which is inexact for every positive finite x except 1 because log(x) is
     then irrational and cannot be an f32 value.  DZ and NV cannot come from
     the log arithmetic (it runs on sanitised lanes), so the cold body raises
     them with one discarded division probe: 1/0 for DZ and 0/0 for NV.  The
     probe result is consumed by an empty asm statement only, never by the
     returned value.
   * Special-value return and the flag-raising operations are on separate
     code paths: the cold body sanitises every special lane to 1.0 before the
     arithmetic and then overwrites the sanitised result with the exact bit
     pattern (0xFF800000 for +-0, 0x7FC00000 for the NaN results, 0x7F800000
     for +Inf).  The division probe runs after the result is formed and
     writes only its own discarded vector. */

#include "../header/highway-logf.h"

#include <stddef.h>
#include <stdint.h>
#include <riscv_vector.h>

/* The LMUL and the per-cell RVV type/material macros of this cell. */
#define HWL_FT f32m1
#define HWL_UT u32m1
#define HWL_IT i32m1
#define HWL_BT b32
#define HWL_FV vfloat32m1_t
#define HWL_UV vuint32m1_t
#define HWL_IV vint32m1_t
#define HWL_BV vbool32_t
#define HWL_VSETVLMAX __riscv_vsetvlmax_e32m1
#define HWL_ENTRY _ZGV1Nxv_logf

/* Intrinsic-name helpers: FV/UV/IV take a float32/uint32/int32 result type,
   UMV a uint32 compare that yields the LMUL's mask type, MM a mask-only
   operation, and the reinterpret/cvt helpers fix both type halves. */
#define HWL_OP_(a, t) __riscv_##a##_##t
#define HWL_OP(a, t) HWL_OP_(a, t)
#define HWL_OP2_(a, t1, t2) __riscv_##a##_##t1##_##t2
#define HWL_OP2(a, t1, t2) HWL_OP2_(a, t1, t2)
#define FV(a) HWL_OP(a, HWL_FT)
#define UV(a) HWL_OP(a, HWL_UT)
#define IV(a) HWL_OP(a, HWL_IT)
#define UMV(a) HWL_OP2(a, HWL_UT, HWL_BT)
#define MM(a) HWL_OP(a, HWL_BT)
#define FU(a) HWL_OP2(vreinterpret_v, HWL_FT, HWL_UT)(a)
#define UF(a) HWL_OP2(vreinterpret_v, HWL_UT, HWL_FT)(a)
#define UI(a) HWL_OP2(vreinterpret_v, HWL_UT, HWL_IT)(a)
#define CVT(a, v) HWL_OP(vfcvt_f_x_v, HWL_FT)(a, v)

/* The exact bit patterns this cell writes for the special-value results. */
#define HWL_NEG_INF UINT32_C(0xff800000) /* log(+-0)                 */
#define HWL_QNAN UINT32_C(0x7fc00000)    /* log(negative), log(NaN)  */
#define HWL_POS_INF UINT32_C(0x7f800000) /* log(+Inf)                */

/* Reduction core: the upstream arithmetic on x, where x is a positive normal
   lane, already multiplied by 2^25 for a subnormal lane.  sub is the mask of
   those scaled subnormal lanes; it only selects the -25 exponent correction.
   No branch, no CSR, no errno.  The four coefficient loads are the one shared
   table of this source. */
static __attribute__((always_inline)) inline HWL_FV
hwl_log_calc (HWL_FV x, HWL_BV sub, size_t vl)
{
  /* exp_bits = BitCast(di, x) + kExpMagicDiff.  kExpMagicDiff is
     0x3F800000 - 0x3F3504F3 = 0x4AFB0D.  The addition is modulo 2^32, exactly
     like the signed integer Add on the upstream bit pattern. */
  const HWL_UV expb = UV (vadd_vx) (FU (x), UINT32_C (0x4afb0d), vl);
  /* Log2p1NoSubnormal: (exp_bits >> 23) - 0x7F, then the subnormal -25. */
  const HWL_IV e2 = UI (UV (vsrl_vx) (expb, 23, vl));
  HWL_IV ei = IV (vsub_vx) (e2, 127, vl);
  const HWL_IV esc = IV (vmerge_vxm) (IV (vmv_v_x) (0, vl), -25, sub, vl);
  ei = IV (vadd_vv) (ei, esc, vl);
  const HWL_FV exp = CVT (ei, vl);

  /* y = Or(And(x, kLowerBits), BitCast(d, Add(And(exp_bits, kManMask),
     kMagic))).  For binary32 kLowerBits is 0, kManMask 0x7FFFFF, kMagic
     0x3F3504F3, so y = bitcast(Add(exp_bits & 0x7FFFFF, 0x3F3504F3)). */
  const HWL_FV y = UF (UV (vadd_vx) (
      UV (vand_vx) (expb, UINT32_C (0x7fffff), vl), UINT32_C (0x3f3504f3),
      vl));

  const HWL_FV ym1 = FV (vfsub_vf) (y, 1.0f, vl);
  const HWL_FV z = FV (vfdiv_vv) (ym1, FV (vfadd_vf) (y, 1.0f, vl), vl);

  /* LogPoly(z), one fused operation per upstream MulAdd. */
  const HWL_FV z2 = FV (vfmul_vv) (z, z, vl);
  const HWL_FV z4 = FV (vfmul_vv) (z2, z2, vl);
  const HWL_FV a = FV (vfmacc_vv) (
      FV (vfmv_v_f) (highway_logf_poly[0], vl), z4,
      FV (vfmv_v_f) (highway_logf_poly[2], vl), vl);
  const HWL_FV b = FV (vfmacc_vv) (
      FV (vfmv_v_f) (highway_logf_poly[1], vl), z4,
      FV (vfmv_v_f) (highway_logf_poly[3], vl), vl);
  const HWL_FV lp = FV (vfmacc_vv) (
      FV (vfmul_vv) (b, z4, vl), z2, a, vl);

  /* MulSub(z, ym1 - lp, exp*kLn2Lo), then subtract ym1, then
     MulSub(exp, kLn2Hi, that).  vfmsac(vd, vs1, vs2) is vs1*vs2 - vd. */
  const HWL_FV p = FV (vfmul_vv) (
      exp, FV (vfmv_v_f) (9.0580006145e-6f, vl), vl);
  const HWL_FV t1 = FV (vfsub_vv) (ym1, lp, vl);
  const HWL_FV t2 = FV (vfmsac_vv) (p, t1, z, vl);
  const HWL_FV t3 = FV (vfsub_vv) (t2, ym1, vl);
  return FV (vfmsac_vf) (t3, 0.69313812256f, exp, vl);
}

/* Hot body: every lane is a positive normal number, so nothing is scaled and
   no lane needs the -25 correction; the subnormal mask is all-false (an
   unsigned compare with zero).  x == 1 is exactly +0 here (z = 0, every
   polynomial term exactly 0), so no extra merge is needed for it. */
static __attribute__((noinline, noclone, riscv_vector_cc)) HWL_FV
hwl_log_hot (HWL_FV x, size_t vl)
{
  const HWL_BV none = UMV (vmsltu_vx) (FU (x), 0, vl);
  return hwl_log_calc (x, none, vl);
}

/* Cold body: at least one lane is not a positive normal number.  It covers
   positive subnormals, +-0, negatives, +Inf, -Inf and NaN.  The upstream
   subnormal trick (multiply by 2^25) is applied exactly; every other cold
   lane is sanitised to 1.0 before that multiply, so the multiply is always
   exact and no special lane can raise a flag through the arithmetic.  After
   the arithmetic the sanitised results are overwritten with the exact bit
   patterns of the special-value contract, and the DZ/NV probe runs last. */
static __attribute__((noinline, noclone, riscv_vector_cc)) HWL_FV
hwl_log_cold (HWL_FV a, size_t vl)
{
  const HWL_UV ix = FU (a);
  const HWL_UV ab = UV (vand_vx) (ix, UINT32_C (0x7fffffff), vl);
  /* (ix - 0x00800000) >= 0x7F000000 holds exactly for x <= max_subnormal and
     for x >= +Inf, i.e. for every lane that is not a positive normal number. */
  const HWL_BV cold = UMV (vmsgeu_vx) (
      UV (vsub_vx) (ix, UINT32_C (0x00800000), vl), UINT32_C (0x7f000000), vl);
  /* Classification of the special lanes.  neg is "sign bit set"; nzneg is a
     negative non-zero value (negative finite, -Inf, negative NaN). */
  const HWL_BV neg = UMV (vmsgtu_vx) (ix, UINT32_C (0x7fffffff), vl);
  const HWL_BV pos = MM (vmnot_m) (neg, vl);
  /* Positive subnormal: ab in [1, 0x007FFFFF] and the sign bit is clear. */
  const HWL_BV sub = MM (vmand_mm) (
      UMV (vmsltu_vx) (UV (vsub_vx) (ab, 1, vl), UINT32_C (0x007fffff), vl),
      pos, vl);
  const HWL_BV sp = MM (vmand_mm) (cold, MM (vmnot_m) (sub, vl), vl);
  const HWL_BV zero = UMV (vmseq_vx) (ab, 0, vl);
  const HWL_BV nzneg = MM (vmand_mm) (neg, MM (vmnot_m) (zero, vl), vl);
  const HWL_BV nanb = UMV (vmsgtu_vx) (ab, UINT32_C (0x7f800000), vl);
  const HWL_BV snan = MM (vmand_mm) (
      nanb, UMV (vmseq_vx) (
                UV (vand_vx) (ab, UINT32_C (0x00400000), vl), 0, vl),
      vl);
  /* log(negative), log(+-Inf) and log(NaN) all produce a quiet NaN; +Inf is
     the only lane that produces +Inf instead. */
  const HWL_BV qnan = MM (vmor_mm) (
      nzneg, MM (vmand_mm) (MM (vmnot_m) (neg, vl), nanb, vl), vl);
  const HWL_BV pinf = UMV (vmseq_vx) (ix, UINT32_C (0x7f800000), vl);
  /* DZ on +-0; NV on negative finite, -Inf and any signalling NaN. */
  const HWL_BV nv = MM (vmor_mm) (
      MM (vmand_mm) (nzneg, MM (vmnot_m) (nanb, vl), vl), snan, vl);

  /* 1.0 * 2^25 is exact, so the scaling multiply raises nothing on the lanes
     it is not meant for; the subnormal lanes get the upstream x * 2^25.  The
     two selects are integer merges on the bit patterns, so no floating-point
     merge can raise a flag either. */
  const HWL_BV nonsub = MM (vmnot_m) (sub, vl);
  const HWL_FV t = FV (vfmul_vf) (
      FV (vfmerge_vfm) (a, 1.0f, nonsub, vl), 0x1p25f, vl);
  const HWL_UV xs = UV (vmerge_vvm) (ix, FU (t), sub, vl);
  const HWL_FV safe = UF (UV (vmerge_vxm) (xs, UINT32_C (0x3f800000), sp, vl));

  HWL_UV rb = FU (hwl_log_calc (safe, sub, vl));
  rb = UV (vmerge_vxm) (rb, HWL_NEG_INF, zero, vl);
  rb = UV (vmerge_vxm) (rb, HWL_QNAN, qnan, vl);
  rb = UV (vmerge_vxm) (rb, HWL_POS_INF, pinf, vl);

  /* Flag probe: its only purpose is the sticky flags of the discarded
     division.  pnum/pden are 1/1 by default (exact), 1/0 for DZ and 0/0 for
     NV; the result feeds an empty asm only.  The trailing *1.0 keeps the
     probe recognisable as an arithmetic probe to the static checker and is
     exact for every result here (finite, Inf, or the quiet 0/0 NaN). */
  HWL_FV pnum = FV (vfmv_v_f) (1.0f, vl);
  HWL_FV pden = FV (vfmv_v_f) (1.0f, vl);
  pden = FV (vfmerge_vfm) (pden, 0.0f, zero, vl);
  pnum = FV (vfmerge_vfm) (pnum, 0.0f, nv, vl);
  pden = FV (vfmerge_vfm) (pden, 0.0f, nv, vl);
  HWL_FV hw_flag_probe = FV (vfmul_vf) (
      FV (vfdiv_vv) (pnum, pden, vl), 1.0f, vl);
  __asm__ volatile ("" :: "vr" (hw_flag_probe));

  return UF (rb);
}

/* Dispatcher: one unsigned compare decides between the two bodies, so a
   register with no cold lane never enters the special-value code. */
static __attribute__((always_inline)) inline HWL_FV
hwl_log_body (HWL_FV a, size_t vl)
{
  const HWL_BV cold = UMV (vmsgeu_vx) (
      UV (vsub_vx) (FU (a), UINT32_C (0x00800000), vl),
      UINT32_C (0x7f000000), vl);
  if (__builtin_expect (MM (vfirst_m) (cold, vl) >= 0, 0))
    return hwl_log_cold (a, vl);
  return hwl_log_hot (a, vl);
}

/* The one external symbol of the translation unit: the unmasked
   scalable-VLA vector-PCS entry.  vsetvlmax is taken here; there is no length
   argument and every VLMAX lane is computed. */
__attribute__((noinline, noclone, riscv_vector_cc))
HWL_FV HWL_ENTRY (HWL_FV input)
{
  const size_t vl = HWL_VSETVLMAX ();
  return hwl_log_body (input, vl);
}
