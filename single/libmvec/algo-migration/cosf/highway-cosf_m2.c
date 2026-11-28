/* SPDX-License-Identifier: Apache-2.0 AND BSD-3-Clause */
/* Copyright (C) 2020 Google LLC */
/* Derived from google/highway @ c7e9bed0ac0506357007d52d2eae0f3880ab19d6, hwy/contrib/math/math-inl.h */
/* Full license text: see ../LICENSES.md */

/* highway cosf, LMUL2 VLA-nomask cell: one self-contained implementation of
   the Highway binary32 cosine, with the full-range reduction and the
   special-value semantics that the upstream algorithm does not have.  This
   translation unit defines exactly one external symbol, the unmasked
   scalable-VLA vector-PCS entry _ZGV2Nxv_cosf; there is no length argument and
   the body takes its own vsetvlmax and computes every lane. */

/* Algorithm source
   ----------------
   google/highway @ c7e9bed0ac0506357007d52d2eae0f3880ab19d6,
   hwy/contrib/math/math-inl.h:
     CosSinImpl<float>::ToInt32 / Poly / CosReduce / CosSignFromQuadrant,
     Cos<float>.
   Copyright 2020 Google LLC.  SPDX-License-Identifier: Apache-2.0 AND
   BSD-3-Clause (upstream math-inl.h carries both); the port and the supplements
   below keep the Apache-2.0 / BSD-3-Clause terms.  Provenance and the license
   summary live in algo-migration/LICENSES.md.

   Upstream scalar algorithm, ported unchanged
   -------------------------------------------
     y  = |x|
     t  = trunc(y * 1/pi)                            (float -> int32 truncation)
     q  = 2*t + 1
     r  = y + q*(-pi/2 part 0)                       (four-part Cody-Waite, FMA)
        = ... part 1 ... part 2 ... part 3           |r| <= pi/2
     sgn= (q & 2) == 0 ? -0.0f : +0.0f               (applied by XOR on r)
     c  = Poly(r XOR sgn)                            sin(r), even/odd in r
   with Poly(z) = z + z^3 * Estrin(z^2, k0,k1,k2,k3) and the constants below,
   which are bit-identical to the upstream literals.  Upstream documents
   "3 ULP" over the valid range |x| <= 39000 and does no range reduction beyond
   the four-part Cody-Waite step, so it has no defined behaviour for
   |x| > 39000, for Inf/NaN, and it is not exact for +-0.

   What this port adds
   -------------------
   1. Full-range reduction.  Every lane with |x| >= 39000 is reduced by a
      Payne-Hanek step implemented here (no scalar libm call anywhere):
      2/pi is held as a 320-bit fixed-point constant; the 24-bit significand m
      of x and its biased exponent e give
          x * 2/pi = m * 2^(e-150) * (2/pi) = G / 2^L,  L = 470 - e,
      and G = m * (2/pi)_320 is evaluated exactly in six 64-bit limbs.  Bit L
      of G and bit L+1 of G are the two low bits of the truncated quotient I =
      floor(x*2/pi); the 128 bits just below L, renormalised from the highest
      set bit, give the fraction to about 2^-127 relative, and the 320-bit
      constant keeps the absolute error below 2^-64 (worst case, e = 254).
      The reduced value r = (I + frac - 1) * pi/2 is formed in double and
      rounded to float once, then the same upstream polynomial is evaluated on
      it.  Because the reduction is exact, this path keeps full relative
      accuracy even when r is tiny (cos near a zero of cosine).
   2. Special values: +-0 -> 1.0f exactly (no inexact); any Inf -> NaN and the
      invalid flag; any NaN (including sNaN) -> quiet NaN.  See hwy_cosf_lane.
   3. Entry policy: the register computes the RNE result whatever frm the
      caller selected and restores the caller's frm, as the other cells of this
      source do (an ABI/test convention, not an upstream claim).

   Per-input path (all forced through the bits of |x|, no scalar libm)
   ------------------------------------------------------------------
     |x| == 0                     -> 1.0f                       (lane scalar)
     Inf, NaN (|x| >= 0x7f800000) -> NaN, quieted, NV on Inf/sNaN (lane scalar)
     |x| >= 0x47185800 (39000.0f) -> Payne-Hanek + upstream polynomial (lane)
     0 < |x| < 39000              -> upstream four-part Cody-Waite + Poly
   A register whose lanes are all in the last row runs one unmasked vector
   body; if any lane needs the first three rows the whole register takes the
   per-lane scalar route.  That route evaluates the same constants, the same
   operation order and the same FMA chain, so for in-domain lanes it is
   bit-identical to the vector body; it is taken instead of masking the vector
   body because the sanitised lanes of a partly-special register would
   otherwise raise a spurious inexact (or, for an Inf lane, a spurious
   invalid-free NaN) on paths the C/ABI state contract expects to be silent.
   Cost: a register with one special lane costs 4..32 scalar lane calls; no
   lane of the measured performance corpus is in that set.

   Accuracy (host analysis of this algorithm with float32 arithmetic, NOT a
   target measurement; the target ULP evidence is produced by the accuracy
   harness)
   --------------------------------------------------------------------------
   The host replica of this exact arithmetic (hwy_cosf_lane, single-rounding
   FMA) was checked against MPFR references over: 59763 random finite bit
   patterns across all exponents, 20000 uniform |x|<32, structured pi/2
   multiples |x|<63, an exponent sweep 2^16..2^127, and 1791 points within a
   few ULP of a zero of cosine up to |x|~6e4.  Worst case 2.11 ULP; every
   sample is inside 3.5 ULP, and about 1.1%..1.4% exceed 1.0 ULP.  That is the
   upstream polynomial, not the reduction: splitting the error shows the exact
   full-range path has a reduction error below 0.89 ULP but a polynomial error
   up to 1.63 ULP, and the in-domain path 1.58 / 1.73 ULP respectively.  So this
   source cannot reach the 1.0 ULP tier with its four-term sin polynomial; a
   longer or refitted polynomial would be a different algorithm, not a
   reduction change, and extra reduction heads would not help.
   Residual in-domain risk: for 1e3 < |x| < 39000 the four-part Cody-Waite
   absolute error is ~2e-7, so an f32 within ~1e-7 of a zero of cosine there
   could exceed 3.5 ULP.  The structured corpora above did not produce such a
   point (worst 2.0 ULP), and it needs a coincidence of ~1e-7 in a random
   full-range corpus (0 of 59763 samples).

   Cell parameters, all defined at the top of this cell:
     HWY_FT HWY_UT HWY_IT HWY_BT HWY_FV HWY_UV HWY_IV HWY_BV
     HWY_VSETVLMAX HWY_ENTRY
   The only external symbol of this translation unit is the unmasked
   scalable-VLA vector-PCS entry _ZGV<LMUL>Nxv_cosf; there is no length
   argument and the body uses vsetvlmax itself. */

#include <stddef.h>
#include <stdint.h>
#include <riscv_vector.h>

/* The LMUL and the per-cell RVV type/material macros of this cell. */
#define HWY_FT f32m2
#define HWY_UT u32m2
#define HWY_IT i32m2
#define HWY_BT b16
#define HWY_FV vfloat32m2_t
#define HWY_UV vuint32m2_t
#define HWY_IV vint32m2_t
#define HWY_BV vbool16_t
#define HWY_VSETVLMAX __riscv_vsetvlmax_e32m2
#define HWY_ENTRY _ZGV2Nxv_cosf

/* ---------------------------------------------------------------------------
   Constants: bit-identical to the upstream literals (the comment gives the
   literal as it appears in math-inl.h; the hex form is exact in binary32).
   ------------------------------------------------------------------------- */
#define HWY_ONE_OVER_PI 0x1.45f306p-2f   /* 0.31830988618379067153f          */
#define HWY_HALF_PI_P0 (-0x1.92p+0f)     /* -0.5f * 3.140625f                */
#define HWY_HALF_PI_P1 (-0x1.fb0p-12f)   /* -0.5f * 0.0009670257568359375f   */
#define HWY_HALF_PI_P2 (-0x1.510p-22f)   /* -0.5f * 6.2771141529083251953e-7f */
#define HWY_HALF_PI_P3 (-0x1.0b4612p-34f) /* -0.5f * 1.2154201256553420762e-10f */
#define HWY_SIN_K0 (-0x1.55554cp-3f)     /* -1.66666597127914428710938e-1f   */
#define HWY_SIN_K1 0x1.110eeep-7f        /* +8.33307858556509017944336e-3f   */
#define HWY_SIN_K2 (-0x1.9f75d6p-13f)    /* -1.981069071916863322258e-4f     */
#define HWY_SIN_K3 0x1.5e150ep-19f       /* +2.6083159809786593541503e-6f    */

/* |x| >= 39000.0f, i.e. the upper end of the range upstream documents. */
#define HWY_MAX_FAST_BITS UINT32_C(0x47185800)
#define HWY_EXP_MASK UINT32_C(0x7f800000)
#define HWY_MANT_MASK UINT32_C(0x007fffff)

/* The 2/pi limbs are one shared table (common/highway/highway-cosf-tables.c,
   declared in ../header/highway.h); HWY_PH_LIMBS is its length, used by the
   reduction below. */
#define HWY_PH_LIMBS 5
#include "../header/highway.h"

/* Sign from bit L of the quotient: L = HWY_PH_SHIFT - e,
   because x * 2/pi = G / 2^L with G = mantissa * (2/pi)_320. */
#define HWY_PH_SHIFT 470

/* 128-bit output cell for the reduced fraction: the two windows below. */
#define HWY_PH_G_LIMBS 6

/* ---------------------------------------------------------------------------
   Host-testable scalar core: no RVV intrinsics, no libm call.
   ------------------------------------------------------------------------- */

static inline uint32_t hwy_bits(float v)
{
  uint32_t b;
  __builtin_memcpy(&b, &v, sizeof b);
  return b;
}

static inline float hwy_from_bits(uint32_t b)
{
  float v;
  __builtin_memcpy(&v, &b, sizeof v);
  return v;
}

/* 2^e as a double for -1022 <= e <= 1023; avoids a libm call in the kernel. */
static inline double hwy_pow2(int e)
{
  uint64_t b = (uint64_t)(e + 1023) << 52;
  double d;
  __builtin_memcpy(&d, &b, sizeof d);
  return d;
}

/* g = mantissa * (2/pi)_320, six limbs, little endian.  mantissa < 2^24, so
   every 64x64 partial product fits an unsigned 128-bit intermediate. */
static inline void hwy_ph_product(uint64_t g[HWY_PH_G_LIMBS], uint32_t mantissa)
{
  uint64_t carry = 0;
  int i;
  for (i = 0; i < HWY_PH_LIMBS; ++i)
    {
      const __uint128_t p = (__uint128_t)mantissa * highway_cosf_two_over_pi[i] + carry;
      g[i] = (uint64_t)p;
      carry = (uint64_t)(p >> 64);
    }
  g[HWY_PH_LIMBS] = carry;
}

/* Bit pos of the six-limb integer; pos >= 0 only. L + 1 <= 329 < 384. */
static inline unsigned hwy_ph_bit(const uint64_t g[HWY_PH_G_LIMBS], int pos)
{
  return (unsigned)((g[pos >> 6] >> (pos & 63)) & UINT64_C(1));
}

/* The 64 bits of the value at positions [hi .. hi-63]; positions below 0 read
   as zero.  With s = hi-63 the window starts in limb s/64 (or is shifted up when
   s is negative), and the bits above s inside that limb come from the next
   limb up. */
static inline uint64_t hwy_ph_window(const uint64_t g[HWY_PH_G_LIMBS], int hi)
{
  uint64_t low, up;
  int idx, off, s;
  if (hi < 0)
    return 0;
  s = hi - 63;
  if (s < 0)
    {
      off = -s;                     /* 1..63 fraction bits only */
      low = g[0];
      up = (HWY_PH_G_LIMBS > 1) ? g[1] : 0;
      return (low << off) | (up >> (64 - off));
    }
  idx = s >> 6;
  off = s & 63;
  low = (idx < HWY_PH_G_LIMBS) ? g[idx] : 0;
  up = (idx + 1 < HWY_PH_G_LIMBS) ? g[idx + 1] : 0;
  if (off == 0)
    return low;
  return (low >> off) | (up << (64 - off));
}

/* Position of the highest set bit below position limit, or -1 if none. */
static inline int hwy_ph_hi_bit(const uint64_t g[HWY_PH_G_LIMBS], int limit)
{
  int idx, off;
  uint64_t w;
  if (limit <= 0)
    return -1;
  idx = (limit - 1) >> 6;
  off = (limit - 1) & 63;
  w = g[idx];
  if (off < 63)
    w &= (UINT64_C(1) << (off + 1)) - 1;
  for (;;)
    {
      if (w != 0)
        return (idx << 6) + 63 - __builtin_clzll(w);
      if (--idx < 0)
        return -1;
      w = g[idx];
    }
}

/* Upstream Poly for binary32: sin(z) ~= z + z^3 * Estrin(z^2, k0..k3).  The
   argument already carries the quadrant sign, exactly as upstream does. */
static inline float hwy_sin_poly(float z)
{
  const float y = z * z;
  const float lo = __builtin_fmaf(y, HWY_SIN_K1, HWY_SIN_K0);
  const float hi = __builtin_fmaf(y, HWY_SIN_K3, HWY_SIN_K2);
  const float y2 = y * y;
  return __builtin_fmaf(__builtin_fmaf(y2, hi, lo), y * z, z);
}

/* Upstream in-domain path, scalar: 0 < |x| < 39000. */
static inline float hwy_cosf_small(float x)
{
  const float y = hwy_from_bits(hwy_bits(x) & UINT32_C(0x7fffffff));
  const int32_t t = (int32_t)(y * HWY_ONE_OVER_PI);
  const int32_t q = t * 2 + 1;
  const float qf = (float)q;
  float r = __builtin_fmaf(qf, HWY_HALF_PI_P0, y);
  uint32_t sign;
  r = __builtin_fmaf(qf, HWY_HALF_PI_P1, r);
  r = __builtin_fmaf(qf, HWY_HALF_PI_P2, r);
  r = __builtin_fmaf(qf, HWY_HALF_PI_P3, r);
  /* (q & 2) == 0 ? -0.0f : +0.0f, i.e. ~q & 2 shifted into the sign bit. */
  sign = (((uint32_t)(q & 2) ^ UINT32_C(2)) << 30);
  return hwy_sin_poly(hwy_from_bits(hwy_bits(r) ^ sign));
}

/* Full-range path: 39000 <= |x| < Inf.  Exact Payne-Hanek reduction, then the
   upstream polynomial on the reduced argument. */
static inline float hwy_cosf_large(float x)
{
  const uint32_t u = hwy_bits(x);
  const int e = (int)((u & HWY_EXP_MASK) >> 23);
  const uint32_t mantissa = (u & HWY_MANT_MASK) | UINT32_C(0x00800000);
  uint64_t g[HWY_PH_G_LIMBS];
  int L, i0, i1, b;
  double frac = 0.0, base, r;
  uint32_t sign;

  hwy_ph_product(g, mantissa);
  L = HWY_PH_SHIFT - e;
  i0 = (int)hwy_ph_bit(g, L);       /* quotient bit 0 */
  i1 = (int)hwy_ph_bit(g, L + 1);   /* quotient bit 1 = t & 1 */
  b = hwy_ph_hi_bit(g, L);
  if (b >= 0)
    {
      /* Two 64-bit windows below the leading bit of the fraction; the loss is
         below 2^-127 relative to the fraction. */
      const uint64_t w1 = hwy_ph_window(g, b);
      const uint64_t w2 = hwy_ph_window(g, b - 64);
      const double a1 = (double)w1 * hwy_pow2(b - 63 - L);
      const double a2 = (double)w2 * hwy_pow2(b - 127 - L);
      frac = a1 + a2;
    }
  /* r = (I + frac - 1) * pi/2; branch so that a tiny fraction keeps its
     relative accuracy when I is odd. */
  base = i0 ? frac : frac - 1.0;
  r = base * 0x1.921fb54442d18p+0;  /* pi/2 rounded to double */
  /* t = I >> 1; the quadrant sign flips cosine for even t, i.e. for i1 == 0. */
  sign = i1 ? 0 : UINT32_C(0x80000000);
  return hwy_sin_poly(hwy_from_bits(hwy_bits((float)r) ^ sign));
}

/* One lane, every input.  This is the semantic reference of the kernel: the
   vector body implements the same arithmetic, and the cold branch of the
   register body calls this function per lane. */
static inline float hwy_cosf_lane(float x)
{
  const uint32_t ab = hwy_bits(x) & UINT32_C(0x7fffffff);
  if (ab >= HWY_EXP_MASK)
    return x - x;                  /* Inf -> NaN (invalid), NaN -> quiet NaN */
  if (ab == 0)
    return 1.0f;                   /* cos(+-0) == 1, exact, no flags */
  if (ab >= HWY_MAX_FAST_BITS)
    return hwy_cosf_large(x);
  return hwy_cosf_small(x);
}

/* ---------------------------------------------------------------------------
   RVV cell.  Everything below needs the cell parameters declared above; the
   scalar core above has no target dependency and can be compiled on the host
   for algorithm checks.
   ------------------------------------------------------------------------- */

#define HWY_OP_(a, t) __riscv_##a##_##t
#define HWY_OP(a, t) HWY_OP_(a, t)
#define HWY_OP2_(a, t1, t2) __riscv_##a##_##t1##_##t2
#define HWY_OP2(a, t1, t2) HWY_OP2_(a, t1, t2)
#define FV_OP(a) HWY_OP(a, HWY_FT)      /* float32 vector result          */
#define UV_OP(a) HWY_OP(a, HWY_UT)      /* uint32 vector result           */
#define IV_OP(a) HWY_OP(a, HWY_IT)      /* int32 vector result            */
#define UM_OP(a) HWY_OP2(a, HWY_UT, HWY_BT) /* uint32 compare -> mask     */
#define MM_OP(a) HWY_OP(a, HWY_BT)      /* mask-only reduction / merge    */
#define FU(a) HWY_OP2(vreinterpret_v, HWY_FT, HWY_UT)(a) /* f32 -> u32 */
#define UF(a) HWY_OP2(vreinterpret_v, HWY_UT, HWY_FT)(a) /* u32 -> f32 */
#define FI(a) HWY_OP2(vreinterpret_v, HWY_FT, HWY_IT)(a) /* f32 -> i32 */
#define IF(a) HWY_OP2(vreinterpret_v, HWY_IT, HWY_FT)(a) /* i32 -> f32 */

/* ---------------------------------------------------------------------------
   Vector body.  Only lanes with 0 < |x| < 39000 may enter it.
   ------------------------------------------------------------------------- */
static __attribute__((always_inline)) inline HWY_FV
hwy_cosf_calc(HWY_FV a, size_t vl)
{
  const HWY_UV ub = FU(a);
  const HWY_UV ab = UV_OP(vand_vx)(ub, UINT32_C(0x7fffffff), vl);
  const HWY_FV y = UF(ab);
  const HWY_IV t = IV_OP(vfcvt_rtz_x_f_v)(FV_OP(vfmul_vf)(y, HWY_ONE_OVER_PI, vl), vl);
  const HWY_IV q = IV_OP(vadd_vx)(IV_OP(vsll_vx)(t, 1, vl), 1, vl);
  const HWY_FV qf = FV_OP(vfcvt_f_x_v)(q, vl);
  /* vfmacc form: the accumulator (y, then rv) is the destination, so the
     live qf never has to be copied into a fresh vector group.  fma rounds
     once, so the operand roles do not change a single bit of the result. */
  HWY_FV rv = FV_OP(vfmacc_vf)(y, HWY_HALF_PI_P0, qf, vl);
  rv = FV_OP(vfmacc_vf)(rv, HWY_HALF_PI_P1, qf, vl);
  rv = FV_OP(vfmacc_vf)(rv, HWY_HALF_PI_P2, qf, vl);
  rv = FV_OP(vfmacc_vf)(rv, HWY_HALF_PI_P3, qf, vl);
  /* ~q & 2, shifted into the sign bit: -0.0f for even t, +0.0f for odd t. */
  {
    const HWY_IV two = IV_OP(vand_vx)(q, 2, vl);
    const HWY_IV flip = IV_OP(vsll_vx)(IV_OP(vxor_vx)(two, 2, vl), 30, vl);
    rv = IF(IV_OP(vxor_vv)(FI(rv), flip, vl));
  }
  {
    const HWY_FV yy = FV_OP(vfmul_vv)(rv, rv, vl);
    const HWY_FV lo = FV_OP(vfmacc_vf)(FV_OP(vfmv_v_f)(HWY_SIN_K0, vl),
                                       HWY_SIN_K1, yy, vl);
    const HWY_FV hi = FV_OP(vfmacc_vf)(FV_OP(vfmv_v_f)(HWY_SIN_K2, vl),
                                       HWY_SIN_K3, yy, vl);
    const HWY_FV y2 = FV_OP(vfmul_vv)(yy, yy, vl);
    const HWY_FV e = FV_OP(vfmacc_vv)(lo, hi, y2, vl);
    return FV_OP(vfmacc_vv)(rv, e, FV_OP(vfmul_vv)(yy, rv, vl), vl);
  }
}

/* Register body: hot vector path, or the per-lane route when any lane needs
   the full-range / special-value handling. */
static __attribute__((always_inline)) inline HWY_FV
hwy_cosf_body(HWY_FV a, size_t vl)
{
  const HWY_UV ub = FU(a);
  const HWY_UV ab = UV_OP(vand_vx)(ub, UINT32_C(0x7fffffff), vl);
  /* |x| == 0 or |x| >= 39000 (which also covers Inf and NaN).  Both tests fold
     into one unsigned compare: (ab - 1) >= (max_bits - 1) holds exactly for
     ab == 0 (wraps to 0xffffffff) and for ab >= max_bits. */
  const HWY_BV special = UM_OP(vmsgeu_vx)(
      UV_OP(vsub_vx)(ab, 1, vl), HWY_MAX_FAST_BITS - 1, vl);
  if (__builtin_expect(MM_OP(vfirst_m)(special, vl) >= 0, 0))
    {
      float in[vl], out[vl];
      size_t i;
      FV_OP(vse32_v)(in, a, vl);
      for (i = 0; i < vl; ++i)
        out[i] = hwy_cosf_lane(in[i]);
      return FV_OP(vle32_v)(out, vl);
    }
  return hwy_cosf_calc(a, vl);
}

/* Entry-side frm protocol (conditional frm write).

   The entries compute the RNE result whatever frm the caller selected and
   restore the caller's frm (same contract as the other cells of this source;
   the ABI suite checks all five legal frm values).

   A write to frm drains the floating-point pipeline, and callers that already
   run in RNE -- all of libmvec's own call sites -- are the common case, so the
   RNE path now reads frm once and writes it zero times.  Only a caller that
   selected a different rounding mode pays for the switch and the restore.
   Both asm blocks carry a "memory" clobber and the read is an output operand,
   so the compiler cannot sink the read past the compute or hoist a store into
   the fast path; the compute body stays a single copy. */
#define HWY_FRM_RNE 0u

static __attribute__((always_inline)) inline unsigned hwy_frm_enter(void)
{
  unsigned frm;
  __asm__ volatile ("frrm %0" : "=r" (frm) : : "memory");
  frm &= 7u;
  if (__builtin_expect(frm != HWY_FRM_RNE, 0))
    __asm__ volatile ("fsrm %0" : : "r" (HWY_FRM_RNE) : "memory");
  return frm;
}

static __attribute__((always_inline)) inline void hwy_frm_leave(unsigned frm)
{
  if (__builtin_expect(frm != HWY_FRM_RNE, 0))
    __asm__ volatile ("fsrm %0" : : "r" (frm) : "memory");
}

/* The one external symbol of the translation unit: the unmasked scalable-VLA
   vector-PCS entry.  vsetvlmax is taken here; there is no length argument and
   every VLMAX lane is computed. */
__attribute__((noinline, noclone, riscv_vector_cc))
HWY_FV HWY_ENTRY(HWY_FV input)
{
  const size_t vl = HWY_VSETVLMAX();
  const unsigned frm = hwy_frm_enter();
  const HWY_FV out = hwy_cosf_body(input, vl);
  hwy_frm_leave(frm);
  return out;
}
