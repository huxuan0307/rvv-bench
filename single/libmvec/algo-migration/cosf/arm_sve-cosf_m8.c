/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/aarch64/fpu/sve/cosf.c and sysdeps/aarch64/fpu/sve/sv_trigf_fallback.h (upstream commit 083fdd7664c8b5ffba0e24d3e099ab26f8611829). */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */
/* arm_sve cosf, LMUL8 cell: single-precision vector cosine, the RVV 1.0
   rewrite of the glibc AArch64 SVE cosf kernel.  This translation unit defines
   exactly one public symbol, the scalable nomask entry _ZGV8Nxv_cosf; it
   includes ../header/arm_sve.h for the algorithm notes and the constant data
   and instantiates the file-local kernel for its own vector type, so nothing
   is resolved from another cell's object.

   The register group is the whole f32 register file (vfloat32m8_t) holding thirty-two
   32-bit lanes at VLEN = 128; masks are vbool4_t.  The frozen per-cell
   form is the masked-negate sign form and the Horner (five chained FTMAD) grouping.

   - vl = vsetvlmax_e32m8 () (VLEN = 128 fixes it at 32 lanes, but the entry
     stays scalable for any other VLEN);
   - the ABI argument is the full vector register group, no length operand;
   - the kernel computes in round-to-nearest and restores the caller frm.  */
#include <riscv_vector.h>
#include <stddef.h>
#include <stdint.h>

#include "../header/arm_sve.h"
/* ------------------------------------------------------------------------ */
/* LMUL plumbing: the intrinsic names are pasted from the per-cell type      */
/* aliases below; each cell defines them once for its own LMUL.             */
/* ------------------------------------------------------------------------ */
#define ASV_F32M f32m8
#define ASV_U32M u32m8
#define ASV_I32M i32m8
#define ASV_BM b4

#define ASV_VF vfloat32m8_t
#define ASV_VU vuint32m8_t
#define ASV_VI vint32m8_t
#define ASV_VB vbool4_t

/* op with a single f32mN / u32mN / i32mN data type suffix.  The extra
   indirection level (ASV_*A) expands the type macros before the ## paste.  */
#define ASV_OP_(o, t) __riscv_##o##_##t
#define ASV_OPA(o, t) ASV_OP_ (o, t)
#define ASV_OP(o) ASV_OPA (o, ASV_F32M)
#define ASV_OPU(o) ASV_OPA (o, ASV_U32M)
#define ASV_OPI(o) ASV_OPA (o, ASV_I32M)
/* op with a data type and a mask type suffix.  */
#define ASV_OP2_(o, t, m) __riscv_##o##_##t##_##m
#define ASV_OP2A(o, t, m) ASV_OP2_ (o, t, m)
#define ASV_OPF2(o) ASV_OP2A (o, ASV_F32M, ASV_BM)
#define ASV_OPU2(o) ASV_OP2A (o, ASV_U32M, ASV_BM)
/* mask-only op.  */
#define ASV_OPM_(o, m) __riscv_##o##_##m
#define ASV_OPMA(o, m) ASV_OPM_ (o, m)
#define ASV_OPM(o) ASV_OPMA (o, ASV_BM)
/* data-type-suffixed op with the _mu (mask-undisturbed) policy suffix; the
   merge operand is the first data argument.  */
#define ASV_OPFMU_(o, t) __riscv_##o##_##t##_mu
#define ASV_OPFMUA(o, t) ASV_OPFMU_ (o, t)
#define ASV_OPFMU(o) ASV_OPFMUA (o, ASV_F32M)
/* data-type-suffixed op that also carries the _rm rounding-mode suffix.  */
#define ASV_OPRM_(o, t) __riscv_##o##_##t##_rm
#define ASV_OPRMA(o, t) ASV_OPRM_ (o, t)
#define ASV_OPIRM(o) ASV_OPRMA (o, ASV_I32M)
/* ------------------------------------------------------------------------ */
/* Constants, verbatim from sysdeps/aarch64/fpu/sve/cosf.c.                  */
/* ------------------------------------------------------------------------ */
#define ASV_NEG_PIO2_1 (-0x1.921fb6p+0f)
#define ASV_NEG_PIO2_2 (0x1.777a5cp-25f)
#define ASV_NEG_PIO2_3 (0x1.ee59dap-50f)
#define ASV_INV_PIO2 (0x1.45f306p-1f)
/* AdvSIMD shift plus the contribution that sets bit 0 of q, as the trig
   instructions expect it.  */
#define ASV_SHIFT (0x1.800002p+23f)
#define ASV_RANGE_VAL (0x1p20f)
#define ASV_INF (__builtin_inff ())

/* ARM-hard-wired single-precision FTMAD coefficient rows: imm 0..4 with a
   non-negative r2 (sine row) and imm 0..4 with a negative r2 (cosine row).
   Written as the exact hexadecimal values of the instruction table.  */
#define ASV_SIN_C0 (0x1p+0f)
#define ASV_SIN_C1 (-0x1.555556p-3f)
#define ASV_SIN_C2 (0x1.11110cp-7f)
#define ASV_SIN_C3 (-0x1.a01172p-13f)
#define ASV_SIN_C4 (0x1.6d3adap-19f)
#define ASV_COS_C0 (0x1p+0f)
#define ASV_COS_C1 (-0x1p-1f)
#define ASV_COS_C2 (0x1.55554cp-5f)
#define ASV_COS_C3 (-0x1.6c0e0ap-10f)
#define ASV_COS_C4 (0x1.9a6f98p-16f)
/* d->pio2 from the same table.  */
#define ASV_PIO2 (0x1.921fb6p+0f)
/* ------------------------------------------------------------------------ */
/* Bit-level helpers.                                                       */
/* ------------------------------------------------------------------------ */
#define ASV_REINT_(a, b) __riscv_vreinterpret_v_##a##_##b
#define ASV_REINT(a, b) ASV_REINT_ (a, b)
#define asv_f2u(x) ASV_REINT (ASV_F32M, ASV_U32M) (x)
#define asv_u2f(x) ASV_REINT (ASV_U32M, ASV_F32M) (x)
#define asv_u2i(x) ASV_REINT (ASV_U32M, ASV_I32M) (x)
#define asv_i2u(x) ASV_REINT (ASV_I32M, ASV_U32M) (x)

/* |x| as a float: a pure integer and, no FP exception.  */
static __attribute__ ((always_inline)) inline ASV_VF
asv_abs (ASV_VF x, size_t vl)
{
  return asv_u2f (ASV_OPU (vand_vx) (asv_f2u (x), UINT32_C (0x7fffffff), vl));
}
/* FTSSEL (r, ctl): bit0 -> 1.0f, bit1 -> negate.  `bit0` is the mask of
   ctl bit0 (also used for the FTMAD row choice).  This cell freezes the
   masked-negate sign form: the quadrant sign is a mask and one masked vfneg,
   so no full-width sign group is built.  It is bit-exact against the XOR form
   for every input, zeros and NaNs included (float negation is exactly a flip
   of the sign bit).  */
static __attribute__ ((always_inline)) inline ASV_VF
asv_tssel (ASV_VF r, ASV_VU ctl, ASV_VB bit0, size_t vl)
{
  ASV_VF f = ASV_OP (vfmerge_vfm) (r, 1.0f, bit0, vl);
  ASV_VB sgn = ASV_OPU2 (vmsne_vx) (
      ASV_OPU (vand_vx) (ctl, UINT32_C (2), vl), 0u, vl);
  return ASV_OPFMU (vfneg_v) (sgn, f, f, vl);
}
/* Merged coefficient row: one scalar broadcast plus a scalar-merge, so a
   coefficient costs one register group for as long as it is live.  */
static __attribute__ ((always_inline)) inline ASV_VF
asv_coef (float sin_c, float cos_c, ASV_VB cos_row, size_t vl)
{
  ASV_VF c = ASV_OP (vfmv_v_f) (sin_c, vl);
  return ASV_OP (vfmerge_vfm) (c, cos_c, cos_row, vl);
}
/* One FTMAD step: y = y * |r2| + (cos row ? cos_c : sin_c), single rounding.
   |r2| is r*r itself, see the FTSMUL note in the header.  The row is merged
   as one scalar broadcast plus a scalar-merge, which keeps a single extra
   register group live per step.  */
static __attribute__ ((always_inline)) inline ASV_VF
asv_tmad (ASV_VF y, ASV_VF r2, float sin_c, float cos_c, ASV_VB cos_row,
          size_t vl)
{
  return ASV_OP (vfmacc_vv) (asv_coef (sin_c, cos_c, cos_row, vl), y, r2, vl);
}
/* The five FTMAD steps, imm 4 down to 0 (cos(r) for an odd quadrant,
   sin(r)/r for an even one).  This cell freezes the Horner grouping (five
   chained FTMAD steps); both groupings use the same coefficient rows and both
   evaluate c0 + c1*r2 + c2*r2^2 + c3*r2^3 + c4*r2^4 in binary32.  */
static __attribute__ ((always_inline)) inline ASV_VF
asv_poly (ASV_VF r2, ASV_VB cos_row, size_t vl)
{
  ASV_VF y = ASV_OP (vfmv_v_f) (0.0f, vl);
  y = asv_tmad (y, r2, ASV_SIN_C4, ASV_COS_C4, cos_row, vl);
  y = asv_tmad (y, r2, ASV_SIN_C3, ASV_COS_C3, cos_row, vl);
  y = asv_tmad (y, r2, ASV_SIN_C2, ASV_COS_C2, cos_row, vl);
  y = asv_tmad (y, r2, ASV_SIN_C1, ASV_COS_C1, cos_row, vl);
  y = asv_tmad (y, r2, ASV_SIN_C0, ASV_COS_C0, cos_row, vl);
  return y;
}
/* Round the caller's frm to RNE and restore it afterwards; the shift trick
   and every rounding step of the kernel assume RNE.  */
static __attribute__ ((always_inline)) inline unsigned
asv_enter_rne (void)
{
  unsigned old;
  __asm__ volatile ("frrm %0" : "=r"(old) : : "memory");
  if (__builtin_expect (old != 0, 0))
    __asm__ volatile ("fsrm zero" : : : "memory");
  return old;
}

static __attribute__ ((always_inline)) inline void
asv_leave_rne (unsigned old)
{
  if (__builtin_expect (old != 0, 0))
    __asm__ volatile ("fsrm %0" : : "r"(old) : "memory");
}
/* ------------------------------------------------------------------------ */
/* Cold path: |x| >= 0x1p20 (but finite), source large_range_reduction() plus */
/* the quadrant-adjusted trig chain.  Straight port, one lane at a time.     */
/* ------------------------------------------------------------------------ */
static __attribute__ ((noinline)) ASV_VF
asv_cosf_special (ASV_VF x, ASV_VF y, ASV_VB cmp, size_t vl);

/* ------------------------------------------------------------------------ */
/* Fast path: |x| < 0x1p20 (plus inf/nan lanes, which come out as NaN).      */
/* ------------------------------------------------------------------------ */
static __attribute__ ((always_inline)) inline ASV_VF
asv_cosf_core (ASV_VF x, size_t vl)
{
  /* q = rint (x * 2/pi) biased by shift; n = q - shift.  Both the fused
     multiply-add and the subtraction are exact in the sense of the source.  */
  ASV_VF q = ASV_OP (vfmv_v_f) (ASV_SHIFT, vl);
  q = ASV_OP (vfmacc_vf) (q, ASV_INV_PIO2, x, vl);
  ASV_VF n = ASV_OP (vfsub_vv) (q, ASV_OP (vfmv_v_f) (ASV_SHIFT, vl), vl);

  /* r = x - n*pi/2, accumulated with the three-part pi/2 expansion.  */
  ASV_VF r = ASV_OP (vfmacc_vf) (x, ASV_NEG_PIO2_1, n, vl);
  r = ASV_OP (vfmacc_vf) (r, ASV_NEG_PIO2_2, n, vl);
  r = ASV_OP (vfmacc_vf) (r, ASV_NEG_PIO2_3, n, vl);

  /* Control value: the low bits of q keep the reduced quadrant.  */
  ASV_VU q_u = asv_f2u (q);
  ASV_VB bit0 = ASV_OPU2 (vmsne_vx) (
      ASV_OPU (vand_vx) (q_u, UINT32_C (1), vl), 0u, vl);

  ASV_VF f = asv_tssel (r, q_u, bit0, vl);
  /* FTSMUL: r2 = r*r, row selection carried by bit0 (see the header).  */
  ASV_VF r2 = ASV_OP (vfmul_vv) (r, r, vl);
  ASV_VF y = asv_poly (r2, bit0, vl);
  ASV_VF res = ASV_OP (vfmul_vv) (f, y, vl);

  /* Seed the special path from the source predicate:
     svacge (pg, x, 0x1p20) and, inside, svaclt (special, x, INF).  */
  ASV_VF ax = asv_abs (x, vl);
  ASV_VB cmp = ASV_OPF2 (vmfge_vf) (ax, ASV_RANGE_VAL, vl);
  if (__builtin_expect (ASV_OPM (vfirst_m) (cmp, vl) >= 0, 0))
    res = asv_cosf_special (x, res, cmp, vl);
  return res;
}

static __attribute__ ((noinline)) ASV_VF
asv_cosf_special (ASV_VF x, ASV_VF y, ASV_VB cmp, size_t vl)
{
  ASV_VF ax = asv_abs (x, vl);
  ASV_VB special = ASV_OPF2 (vmflt_vf) (ax, ASV_INF, vl);
  special = ASV_OPM (vmand_mm) (cmp, special, vl);

  ASV_VU ix = asv_f2u (x);
  /* x_e_m32 = (int) (ix >> 23) - (127 + 32); the sign bit contributes a
     multiple of 8, so it drops out of both the row index and the offset.  */
  ASV_VI e = asv_u2i (ASV_OPU (vsrl_vx) (ix, 23, vl));
  e = ASV_OPI (vsub_vx) (e, 159, vl);

  /* idx = ((x_e_m32 >> 3) + 3) & 15, then scaled to bytes for vluxei32.  */
  ASV_VU idx = asv_i2u (ASV_OPI (vadd_vx) (ASV_OPI (vsra_vx) (e, 3, vl), 3, vl));
  idx = ASV_OPU (vand_vx) (idx, UINT32_C (15), vl);
  ASV_VU off = ASV_OPU (vsll_vx) (idx, 2, vl);

  ASV_VF d0 = ASV_OP (vluxei32_v) (arm_sve_cosf_tab_d0, off, vl);
  ASV_VF d1 = ASV_OP (vluxei32_v) (arm_sve_cosf_tab_d1, off, vl);
  ASV_VF d2 = ASV_OP (vluxei32_v) (arm_sve_cosf_tab_d2, off, vl);
  ASV_VF d3 = ASV_OP (vluxei32_v) (arm_sve_cosf_tab_d3, off, vl);

  /* Rebuild the exponent from x_e_m32 & 7 so that x_reduced is in
     [2^32, 2^39); the mantissa and the sign are kept.  */
  ASV_VI masked = ASV_OPI (vand_vx) (e, 7, vl);
  ASV_VU new_ep = ASV_OPU (vsll_vx) (
      asv_i2u (ASV_OPI (vadd_vx) (masked, 159, vl)), 23, vl);
  ASV_VU mant = ASV_OPU (vand_vx) (ix, UINT32_C (0x807fffff), vl);
  ASV_VF xr = asv_u2f (ASV_OPU (vor_vv) (new_ep, mant, vl));

  /* ph = two_prod (xr, d0), pm = two_prod (xr, d1), pl = two_prod (xr, d2):
     hi = a*b (rounded), lo = a*b - hi (single-rounded residual).  */
  ASV_VF ph_hi = ASV_OP (vfmul_vv) (xr, d0, vl);
  ASV_VF ph_lo = ASV_OP (vfmsac_vv) (ph_hi, xr, d0, vl);
  ASV_VF pm_hi = ASV_OP (vfmul_vv) (xr, d1, vl);
  ASV_VF pm_lo = ASV_OP (vfmsac_vv) (pm_hi, xr, d1, vl);
  ASV_VF pl_hi = ASV_OP (vfmul_vv) (xr, d2, vl);
  ASV_VF pl_lo = ASV_OP (vfmsac_vv) (pl_hi, xr, d2, vl);

  /* kd = FRINTA (ph_lo + pm_hi); RMM is RVV's round-to-nearest-ties-away.  */
  ASV_VF sum_hi = ASV_OP (vfadd_vv) (ph_lo, pm_hi, vl);
  ASV_VI ki = ASV_OPIRM (vfcvt_x_f_v) (sum_hi, __RISCV_FRM_RMM, vl);
  ASV_VF kd = ASV_OP (vfcvt_f_x_v) (ki, vl);

  /* y_hi = (ph_lo - kd) + pm_hi; y_mid = fast_two_sum (pm_lo, pl_hi); */
  ASV_VF y_hi = ASV_OP (vfadd_vv) (ASV_OP (vfsub_vv) (ph_lo, kd, vl), pm_hi,
                                  vl);
  ASV_VF y_mid_hi = ASV_OP (vfadd_vv) (pm_lo, pl_hi, vl);
  ASV_VF t = ASV_OP (vfsub_vv) (y_mid_hi, pm_lo, vl);
  ASV_VF y_mid_lo = ASV_OP (vfsub_vv) (pl_hi, t, vl);
  ASV_VF y_lo = ASV_OP (vfmacc_vv) (pl_lo, xr, d3, vl);
  y_hi = ASV_OP (vfadd_vv) (y_hi, y_mid_hi, vl);
  y_lo = ASV_OP (vfadd_vv) (y_lo, y_mid_lo, vl);

  /* remainder = y_lo*pio2 + y_hi*pio2 (one multiply, one fma).  */
  ASV_VF pio2 = ASV_OP (vfmv_v_f) (ASV_PIO2, vl);
  ASV_VF rem = ASV_OP (vfmul_vv) (y_lo, pio2, vl);
  rem = ASV_OP (vfmacc_vv) (rem, y_hi, pio2, vl);

  /* quadrant = ki + 1 for the trig control word, then the same chain.  */
  ASV_VU quad = asv_i2u (ASV_OPI (vadd_vx) (ki, 1, vl));
  ASV_VB bit0 = ASV_OPU2 (vmsne_vx) (
      ASV_OPU (vand_vx) (quad, UINT32_C (1), vl), 0u, vl);
  ASV_VF f = asv_tssel (rem, quad, bit0, vl);
  ASV_VF r2 = ASV_OP (vfmul_vv) (rem, rem, vl);
  ASV_VF poly = asv_poly (r2, bit0, vl);
  ASV_VF cold = ASV_OP (vfmul_vv) (f, poly, vl);

  return ASV_OP (vmerge_vvm) (y, cold, special, vl);
}
/* flatten: the core is a static inline function, so -O2 alone would otherwise
   be free to emit an out-of-line vector-ABI call that costs a whole-register
   move plus a vsetvl-zero preamble per entry.  */
__attribute__ ((noinline, noclone, flatten, riscv_vector_cc)) vfloat32m8_t
_ZGV8Nxv_cosf (vfloat32m8_t x)
{
  /* The VLA ABI guarantees VLEN >= 128, so this VLMAX is at least 32 and
     the returned vector group is fully covered; no vl == 0 guard is needed
     (it would cost a vsetvli, a branch and a register move per call).  */
  const size_t vl = __riscv_vsetvlmax_e32m8 ();
  unsigned old = asv_enter_rne ();
  vfloat32m8_t r = asv_cosf_core (x, vl);
  asv_leave_rne (old);
  return r;
}
