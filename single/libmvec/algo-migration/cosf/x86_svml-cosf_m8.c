/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2014-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/x86_64/fpu/multiarch/svml_s_cosf{4,8,16}_core_{sse4,avx2,avx512}.S and sysdeps/x86_64/fpu/svml_s_trig_data.S */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */
/* x86_svml cosf, LMUL8 VLA-nomask cell: the ABI entry and the algorithm body.

   x86-64 SVML assembly kernel -> RVV intrinsics.
   Source algorithm: GNU libc sysdeps/x86_64/fpu/multiarch/
     svml_s_cosf4_core_sse4.S (SSE4, 4 lanes),
     svml_s_cosf8_core_avx2.S (AVX2, 8 lanes),
     svml_s_cosf16_core_avx512.S (AVX-512F, 16 lanes),
     svml_s_trig_data.S (constants);
   the FMA path of the AVX2/AVX-512 kernels is the sequence this cell keeps
   (three part PI and the *_FMA polynomial coefficients).  The ifunc
   dispatchers svml_s_cosf{4,8,16}_core.c are x86 specific and are not
   migrated.

   Algorithm (as documented in the assembly kernels)
   -------------------------------------------------
   cos(x) = sin(x + Pi/2), so with t = x + Pi/2:
     n_sh = t * (1/Pi) + RShifter            (RShifter = 1.5 * 2^23)
     n    = n_sh - RShifter                  (round-to-nearest integer)
     s    = (bits (n_sh) << 31)              (octant parity -> sign bit)
     q    = n - 0.5
     r    = x - q*PI1 - q*PI2 - q*PI3        (PI split for the FMA path)
     t2   = r XOR s                          (sign folded into the odd poly)
     r2   = r * r
     P    = A9 + r2*(A7 + r2*(A5 + r2*A3))   (A3/A5_FMA/A7_FMA/A9_FMA)
     out  = t2 + t2*r2*P
   |x| > RangeReductionVal (1.0e4) or NaN/inf is the cold path: the assembly
   spills the vector and calls scalar cosf lane by lane, which also supplies
   the Payne-Hanek reduction, NaN quieting and the Inf invalid operation.

   Migration notes
   ---------------
   * Every fixed-lane operation of the assembly becomes one RVV intrinsic; the
     lane count comes from VLMAX, so each LMUL is its own translation unit with
     its own symbol.
   * The cold path does NOT call scalar libm (no cosf reference).  Each cold
     lane is reduced by a self-contained Payne-Hanek step (2/Pi bit product in
     224-bit fixed point, computed with 64-bit integer multiply-accumulate) and
     evaluated with double Taylor polynomials for sin/cos on |r| <= Pi/4.
     NaN is quieted by x + 0 and +-inf becomes the canonical qNaN through
     x - x, which raises invalid exactly like the scalar call did.
   * Not migrated on purpose (r0 keeps the source behaviour): the assembly does
     not touch the rounding mode, and it raises inexact on every argument
     including +-0 and tiny results; no frm save/restore and no tiny-argument
     special case is added here.
   * Entry structure: the hot body is its own leaf function and the entry is a
     thin cold-lane test plus two tail calls.  An entry that both ran the hot
     body and called the cold repair would be a non-leaf and pay the whole
     callee-saved vector set in its prologue, which is why this wide unit
     splits.

   Constants, the intrinsic name construction and the cold path live in this
   file; the provenance is in ../header/x86_svml.h, which also declares the 2/Pi
   constant table defined in ../common/x86_svml/x86_svml-cosf-tables.c.
*/

#include "../header/x86_svml.h"

/* ---- per-cell type parameter macro set ---- */
#define FT          f32m8
#define UT          u32m8
#define BT          b4
#define FV          vfloat32m8_t
#define UV          vuint32m8_t
#define BV          vbool4_t
#define SETVLMAX    __riscv_vsetvlmax_e32m8
#define F2U(a)      __riscv_vreinterpret_v_f32m8_u32m8 (a)
#define U2F(a)      __riscv_vreinterpret_v_u32m8_f32m8 (a)
#define SYMBOL      _ZGV8Nxv_cosf

/* ---- constants: __svml_s_trig_data (svml_s_trig_data.S) ----
   A float32 constant is taken from the data file as its bit pattern, not as a
   hand-written hex-float literal: the literal form is the biased exponent plus
   the 23-bit mantissa field shifted left by one, and transcribing the raw field
   (A5 0x3c088768 written as 0x1.088768p-7 instead of 0x1.110ed0p-7) silently
   moves the result by ~1e-4.  The union conversion folds to a single pool word
   at every optimisation level. */
typedef union { uint32_t u; float f; } svml_f32_bits_t;
static inline float svml_f32_bits (uint32_t u)
{
  svml_f32_bits_t b;
  b.u = u;
  return b.f;
}
#define SVML_HALF_PI    svml_f32_bits (UINT32_C (0x3fc90fdb)) /* __sHalfPI     */
#define SVML_INV_PI     svml_f32_bits (UINT32_C (0x3ea2f983)) /* __sInvPI      */
#define SVML_RSHIFTER   svml_f32_bits (UINT32_C (0x4b400000)) /* __sRShifter   */
#define SVML_ONE_HALF   svml_f32_bits (UINT32_C (0x3f000000)) /* __sOneHalf    */
#define SVML_PI1_FMA    svml_f32_bits (UINT32_C (0x40490fdb)) /* __sPI1_FMA    */
#define SVML_PI2_FMA    svml_f32_bits (UINT32_C (0xb3bbbd2e)) /* __sPI2_FMA    */
#define SVML_PI3_FMA    svml_f32_bits (UINT32_C (0xa7772ced)) /* __sPI3_FMA    */
#define SVML_A3         svml_f32_bits (UINT32_C (0xbe2aaaa6)) /* __sA3         */
#define SVML_A5_FMA     svml_f32_bits (UINT32_C (0x3c088768)) /* __sA5_FMA     */
#define SVML_A7_FMA     svml_f32_bits (UINT32_C (0xb94fb6cf)) /* __sA7_FMA     */
#define SVML_A9_FMA     svml_f32_bits (UINT32_C (0x362ec335)) /* __sA9_FMA     */
#define SVML_ABS_MASK   UINT32_C (0x7fffffff)
#define SVML_RR_VAL     UINT32_C (0x461c4000) /* __sRangeReductionVal, 1.0e4f */

/* ---- intrinsic name construction, one suffix set per cell ---- */
#define SVML_N1_(a, s, t) __riscv_##a##s##_##t
#define SVML_N1(a, s, t) SVML_N1_ (a, s, t)
#define SVML_N2_(a, s, t, m) __riscv_##a##s##_##t##_##m
#define SVML_N2(a, s, t, m) SVML_N2_ (a, s, t, m)

#define SVML_ADDF(a, s, vl)         SVML_N1 (vfadd, _vf, FT) (a, s, vl)
#define SVML_SUB(a, b, vl)          SVML_N1 (vfsub, _vv, FT) (a, b, vl)
#define SVML_SUBF(a, s, vl)         SVML_N1 (vfsub, _vf, FT) (a, s, vl)
#define SVML_MUL(a, b, vl)          SVML_N1 (vfmul, _vv, FT) (a, b, vl)
#define SVML_MACCVV(vd, a, b, vl)   SVML_N1 (vfmacc, _vv, FT) (vd, a, b, vl)
#define SVML_MACCVF(vd, s, vs, vl)  SVML_N1 (vfmacc, _vf, FT) (vd, s, vs, vl)
#define SVML_NMSACVF(vd, s, vs, vl) SVML_N1 (vfnmsac, _vf, FT) (vd, s, vs, vl)
#define SVML_MVVF(s, vl)            SVML_N1 (vfmv, _v_f, FT) (s, vl)
#define SVML_SLL(a, s, vl)          SVML_N1 (vsll, _vx, UT) (a, s, vl)
#define SVML_AND(a, s, vl)          SVML_N1 (vand, _vx, UT) (a, s, vl)
#define SVML_XOR(a, b, vl)          SVML_N1 (vxor, _vv, UT) (a, b, vl)
#define SVML_SGTU(a, s, vl)         SVML_N2 (vmsgtu, _vx, UT, BT) (a, s, vl)
#define SVML_FIRST(m, vl)           SVML_N1 (vfirst, _m, BT) (m, vl)
#define SVML_LOAD(p, vl)            SVML_N1 (vle32, _v, FT) (p, vl)
#define SVML_STORE(p, v, vl)        SVML_N1 (vse32, _v, FT) (p, v, vl)

static inline uint32_t svml_cold_word (const uint32_t q[8], unsigned i)
{
  return i < 8u ? q[i] : 0u;
}

/* 64 bits of an 8-word little-endian product starting at bit ``bitpos``;
   0 <= bitpos and bitpos + 64 <= 256 in every call below.  */
static inline uint64_t svml_cold_bits64 (const uint32_t q[8], unsigned bitpos)
{
  unsigned w = bitpos >> 5;
  unsigned off = bitpos & 31u;
  uint64_t lo = (uint64_t) svml_cold_word (q, w)
		| ((uint64_t) svml_cold_word (q, w + 1) << 32);
  if (off == 0)
    return lo;
  return (lo >> off) | ((uint64_t) svml_cold_word (q, w + 2) << (64 - off));
}

/* sin(r), |r| <= Pi/4 + rounding, double Taylor (truncation ~7.5e-12 abs).
   The hex literals are the correctly rounded doubles of -1/11!, 1/9!, ... so
   that -frounding-math does not turn them into runtime divisions.  */
static inline double svml_cold_sin (double r)
{
  double r2 = r * r;
  double p = -0x1.ae64567f544e4p-26;
  p = p * r2 + 0x1.71de3a556c734p-19;
  p = p * r2 + -0x1.a01a01a01a01ap-13;
  p = p * r2 + 0x1.1111111111111p-7;
  p = p * r2 + -0x1.5555555555555p-3;
  p = p * r2 + 1.0;
  return r * p;
}

/* cos(r), |r| <= Pi/4 + rounding.  */
static inline double svml_cold_cos (double r)
{
  double r2 = r * r;
  double p = 0x1.1eed8eff8d898p-29;
  p = p * r2 + -0x1.27e4fb7789f5cp-22;
  p = p * r2 + 0x1.a01a01a01a01ap-16;
  p = p * r2 + -0x1.6c16c16c16c17p-10;
  p = p * r2 + 0x1.5555555555555p-5;
  p = p * r2 + -0x1p-1;
  p = p * r2 + 1.0;
  return p;
}

/* Cold lane: |x| > 1.0e4, NaN or +-inf.  The assembly spills and calls scalar
   cosf here; this is the self-contained replacement (no libm reference).

   Payne-Hanek: x = M * 2**ep with a 24-bit integer M, so
   x * 2/Pi = (M * floor (2/Pi * 2^224)) * 2**(ep-224); the 224-bit product
   gives the fractional part to ~2**-64 and the quadrant parity, which is all
   the reduction needs.  Remainder r = d * Pi/2 with |d| <= 1/2.  */
static __attribute__ ((noinline)) float
svml_cosf_cold_lane (float x)
{
  uint32_t b;
  __builtin_memcpy (&b, &x, sizeof b);
  uint32_t ax = b & SVML_ABS_MASK;
  if (ax > UINT32_C (0x7f800000))
    return x + 0.0f;		/* NaN: quiet (invalid only for sNaN) */
  if (ax == UINT32_C (0x7f800000))
    return x - x;		/* +-inf: invalid + canonical qNaN */

  unsigned e = ax >> 23;
  uint32_t m = (ax & UINT32_C (0x7fffff)) | UINT32_C (0x800000);
  int ep = (int) e - 150;	/* x = m * 2**ep, normal and |x| > 1e4 */

  uint32_t q[8];
  uint64_t carry = 0;
  for (unsigned i = 0; i < 7u; ++i)
    {
      uint64_t acc = (uint64_t) m * x86_svml_cosf_two_over_pi_bits[i] + carry;
      q[i] = (uint32_t) acc;
      carry = acc >> 32;
    }
  q[7] = (uint32_t) carry;

  unsigned sh = (unsigned) (224 - ep);	/* 143 .. 233 */
  uint64_t frac = svml_cold_bits64 (q, sh - 64);
  unsigned k = (unsigned) (svml_cold_bits64 (q, sh) & UINT64_C (3));

  double d = (double) frac * 0x1p-64;
  if (d >= 0.5)
    {
      d -= 1.0;
      k = (k + 1u) & 3u;
    }
  double r = d * 0x1.921fb54442d18p+0;	/* Pi/2 */
  double res;
  switch (k)
    {
    case 0:
      res = svml_cold_cos (r);
      break;
    case 1:
      res = -svml_cold_sin (r);
      break;
    case 2:
      res = -svml_cold_cos (r);
      break;
    default:
      res = svml_cold_sin (r);
      break;
    }
  return (float) res;
}

/* Cold-lane repair, kept out of line so the hot body keeps its vector
   register budget (the assembly kernel branches out of the hot body into a
   scalar loop in the same way).  */
static __attribute__ ((noinline)) FV
svml_cosf_cold_fixup (FV x, FV out, size_t vl)
{
  float xs[vl], ys[vl];
  SVML_STORE (xs, x, vl);
  SVML_STORE (ys, out, vl);
  for (size_t i = 0; i < vl; ++i)
    {
      uint32_t b;
      __builtin_memcpy (&b, &xs[i], sizeof b);
      if ((b & SVML_ABS_MASK) > SVML_RR_VAL)
	ys[i] = svml_cosf_cold_lane (xs[i]);
    }
  return SVML_LOAD (ys, vl);
}

/* The assembly kernel body, |x| <= 1e4 lanes.  */
static inline __attribute__ ((always_inline)) FV
svml_cosf_core_body (FV x, size_t vl)
{
  /* 1) range reduction to [-Pi/2, Pi/2] (cos to sin transformation).  */
  FV t = SVML_ADDF (x, SVML_HALF_PI, vl);
  FV rsh = SVML_MVVF (SVML_RSHIFTER, vl);
  FV nsh = SVML_MACCVF (rsh, SVML_INV_PI, t, vl);	/* t*(1/Pi)+RShifter */
  UV sgn = SVML_SLL (F2U (nsh), 31, vl);	/* octant parity to sign */
  FV n = SVML_SUB (nsh, rsh, vl);
  FV q = SVML_SUBF (n, SVML_ONE_HALF, vl);
  FV r = SVML_NMSACVF (x, SVML_PI1_FMA, q, vl);
  r = SVML_NMSACVF (r, SVML_PI2_FMA, q, vl);
  r = SVML_NMSACVF (r, SVML_PI3_FMA, q, vl);

  /* 2) destination sign folded into the odd polynomial.  */
  FV ts = U2F (SVML_XOR (F2U (r), sgn, vl));
  FV r2 = SVML_MUL (r, r, vl);
  FV p = SVML_MVVF (SVML_A9_FMA, vl);
  p = SVML_MACCVV (SVML_MVVF (SVML_A7_FMA, vl), r2, p, vl);
  p = SVML_MACCVV (SVML_MVVF (SVML_A5_FMA, vl), r2, p, vl);
  p = SVML_MACCVV (SVML_MVVF (SVML_A3, vl), r2, p, vl);
  p = SVML_MUL (r2, p, vl);
  FV out = SVML_MACCVV (ts, p, ts, vl);		/* ts + ts*r2*P */
  return out;
}

/* Cold-lane test: |x| > 1e4 (NaN and inf have larger bit patterns too).  */
static inline __attribute__ ((always_inline)) BV
svml_cosf_cold_mask (FV x, size_t vl)
{
  return SVML_SGTU (SVML_AND (F2U (x), SVML_ABS_MASK, vl), SVML_RR_VAL, vl);
}

/* Hot body as its own leaf function: it contains no call, so it does not pay
   the callee-saved vector register save/restore of a non-leaf entry.  All
   cold lanes are handled before it is entered.  */
static __attribute__ ((noinline, noclone, riscv_vector_cc)) FV
svml_cosf_hot (FV x, size_t vl)
{
  return svml_cosf_core_body (x, vl);
}

/* All-cold path: the hot result is computed first, then the cold lanes are
   repaired out of line (the reduction is redone, which only the cold batch
   pays).  */
static __attribute__ ((noinline)) FV
svml_cosf_cold_all (FV x, size_t vl)
{
  return svml_cosf_cold_fixup (x, svml_cosf_hot (x, vl), vl);
}

/* Public scalable (VLA) unmasked entry: thin wrapper, no vector value stays
   live across the tail calls.  */
__attribute__ ((noinline, noclone, riscv_vector_cc))
FV SYMBOL (FV input)
{
  size_t vl = SETVLMAX ();
  if (__builtin_expect (SVML_FIRST (svml_cosf_cold_mask (input, vl), vl) >= 0, 0))
    return svml_cosf_cold_all (input, vl);
  return svml_cosf_hot (input, vl);
}
