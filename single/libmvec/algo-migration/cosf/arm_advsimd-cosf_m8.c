/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from glibc sysdeps/aarch64/fpu/advsimd/cosf.c and sysdeps/aarch64/fpu/advsimd/v_trigf_fallback.h, glibc revision 083fdd7664c8b5ffba0e24d3e099ab26f8611829. */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* arm_advsimd cosf, LMUL8 cell (scalable vector length, unmasked): the ABI
   entry and the algorithm body.  Everything this translation unit needs
   outside itself (provenance, algorithm notes, constant tables) comes from
   ../header/arm_advsimd.h.

   Entry shape: split entry.  The ABI entry only computes the cold-lane mask
   and tail-calls one of two out-of-line bodies, so the hot body is a leaf and
   the compiler saves only the callee-saved groups that body writes; without
   the split the cold call site forces every value live at the branch into a
   callee-saved group.  Price: one tail call on every call.  This shape
   measured best on this cell.
   Polynomial form: Horner, c0 + u*(c1 + u*(c2 + u*c3)) with u = r^2: one
   product less and one more level of dependency; on this cell the Estrin form
   measured 8.7 % worse cycles per element and 4.7 % worse cycles per call.

   The entry carries no vector-length argument: the body runs over the whole
   register group, whose length is taken here from vsetvlmax, so the cell
   works for any VLEN.  */

#include <riscv_vector.h>
#include <stddef.h>
#include <stdint.h>

#include "../header/arm_advsimd.h"

/* ---- per-cell token aliases --------------------------------------------
   This cell fixes LMUL at LMUL8.  With SEW = 32 the mask suffix of every
   mask-carrying intrinsic is SEW/LMUL, here b4, and the matching C type is
   vbool4_t.  */
#define AM_BN b4
#define AM_BT vbool4_t
#define AM_F32B f32m8_b4
#define AM_F32L f32m8
#define AM_U32L u32m8
#define AM_I32L i32m8

#define AM_FT vfloat32m8_t
#define AM_UT vuint32m8_t
#define AM_IT vint32m8_t

/* __riscv_<op>_<element type> for the three element kinds.  */
#define AM_OP_(a, t) __riscv_##a##_##t
#define AM_OP(a, t) AM_OP_(a, t)
#define AM_FOP(a) AM_OP (a, AM_F32L)
#define AM_UOP(a) AM_OP (a, AM_U32L)
#define AM_IOP(a) AM_OP (a, AM_I32L)
/* __riscv_<op>_f32m8_b4 for mask producers / consumers.  */
#define AM_MOP(a) AM_OP (a, AM_F32B)
/* v_any_u32: true when at least one lane of the mask is set.  vfirst_m takes
   the mask type only, so it is named from the bare b4 suffix.  */
#define AM_ANY(m) (AM_OP (vfirst_m, AM_BN) (m, vl) >= 0)

/* vreinterpret between the three element kinds.  */
#define AM_RFTOU __riscv_vreinterpret_v_f32m8_u32m8
#define AM_RUTOF __riscv_vreinterpret_v_u32m8_f32m8
#define AM_RITOU __riscv_vreinterpret_v_i32m8_u32m8
#define AM_RUTOI __riscv_vreinterpret_v_u32m8_i32m8

/* Element-wise forms, named after the source operations they carry.  */
#define AM_BROADCAST(c) AM_FOP (vfmv_v_f) (c, vl)
#define AM_FADD(a, b) AM_FOP (vfadd_vv) (a, b, vl)
#define AM_FSUB(a, b) AM_FOP (vfsub_vv) (a, b, vl)
#define AM_FMUL(a, b) AM_FOP (vfmul_vv) (a, b, vl)
#define AM_FABS(a) AM_FOP (vfabs_v) (a, vl)
/* d + c*x (vfmacc.vv)  */
#define AM_FMAC(c, x, d) AM_FOP (vfmacc_vv) (d, c, x, vl)
/* c + s*x (vfmacc.vf: one rounding, scalar s as in the source)  */
#define AM_FMACS(c, s, x) AM_FOP (vfmacc_vf) (c, s, x, vl)
/* b*c - a (vfmsac.vv: the first operand is the one that is subtracted;
   spelled this way so TwoProd's residual reads like the source's
   vfmaq_f32 (vnegq_f32 (hi), a, b)).  */
#define AM_FMS(a, b, c) AM_FOP (vfmsac_vv) (a, b, c, vl)
/* a - s*b (vfnmsac.vf: the vfmsq_laneq_f32 replacement)  */
#define AM_FNMS(a, s, b) AM_FOP (vfnmsac_vf) (a, s, b, vl)
/* a - b*c (vfnmsac.vv)  */
#define AM_FNMSV(a, b, c) AM_FOP (vfnmsac_vv) (a, b, c, vl)
/* (int) x and (float) x, both at the current frm  */
#define AM_FCVT_X(x) AM_IOP (vfcvt_x_f_v) (x, vl)
#define AM_FCVT_FX(x) AM_FOP (vfcvt_f_x_v) (x, vl)

/* ---- constants (cosf.c) ------------------------------------------------ */
#define AM_INV_PI 0x1.45f306p-2f
#define AM_PI_1 0x1.921fb6p+1f
#define AM_PI_2 -0x1.777a5cp-24f
#define AM_PI_3 -0x1.ee59dap-49f
/* Range threshold for the cold-path branch (|x| >= 2^20 -> special path).  */
#define AM_RANGE_VAL 0x1p20f

/* Semantic note (differs from the upstream AdvSIMD source, recorded as a gap):
   the range test below uses vmfge.vf, a *signalling* compare, so a quiet NaN
   operand raises NV, whereas upstream's FACGE is quiet and raises nothing.  The
   other NV source is vfcvt.x.f.v on out-of-range/NaN inputs in the if-converted
   fast path (value discarded by the later merge).  Neither changes the results
   (NaN/Inf outputs stay correct) but both widen the flags state; the two
   sources were not separated by a differential experiment.  */

#define AM_COEF0 -0x1.55554ep-3f
#define AM_COEF1 0x1.110f22p-7f
#define AM_COEF2 -0x1.9f7cd6p-13f
#define AM_COEF3 0x1.5e6364p-19f

/* ---- special domain tables and coefficients (v_trigf_fallback.h) ------- */

/* eval_data (v_trigf_fallback.h): rescale the 4/pi-scaled remainder to
   radians, then the sin / cos-1 polynomials on [-pi/2, pi/2].  */
#define AM_PI_OVER_4_HI 0x1.921fb6p-1f
#define AM_PI_OVER_4_LO -0x1.777a5cp-26f
#define AM_SIN0 -0x1.555546p-3f
#define AM_SIN1 0x1.11076p-7f
#define AM_SIN2 -0x1.994eb4p-13f
#define AM_COSM1_0 -0x1p-1f
#define AM_COSM1_1 0x1.55554ap-5f
#define AM_COSM1_2 -0x1.6c0c1ap-10f
#define AM_COSM1_3 0x1.99e0eep-16f

/* ---- elementary building blocks --------------------------------------- */

/* TwoProd: hi = a*b, lo = the exact residual a*b - hi (one fused op).  */
static inline __attribute__ ((always_inline)) void
am_two_prod (AM_FT a, AM_FT b, AM_FT *hi, AM_FT *lo, size_t vl)
{
  AM_FT h = AM_FMUL (a, b);
  *hi = h;
  *lo = AM_FMS (h, a, b);
}

/* FastTwoSum (requires |a| >= |b|): hi = a+b, lo = the bits lost there.  */
static inline __attribute__ ((always_inline)) void
am_fast_two_sum (AM_FT a, AM_FT b, AM_FT *hi, AM_FT *lo, size_t vl)
{
  AM_FT h = AM_FADD (a, b);
  AM_FT t = AM_FSUB (h, a);
  *hi = h;
  *lo = AM_FSUB (b, t);
}

/* vrndaq_f32 (FRINTA) substitute: round at the current frm and convert back.
   The result is exactly integral, so the integer stage is lossless.  */
static inline __attribute__ ((always_inline)) AM_FT
am_round_rint (AM_FT x, size_t vl)
{
  return AM_FCVT_FX (AM_FCVT_X (x));
}

/* Indexed gather from one of the two special-domain tables.

   The index vector of a vector indexed load holds *byte* offsets, not element
   indices (RISC-V V spec, vector-common: "rs1 base address, vs2 byte
   offsets"); the element width of the index vector only decides how wide an
   offset can be encoded.  Scale the element index by sizeof (float) here, as
   the RISC-V V specification requires.  */
static inline __attribute__ ((always_inline)) AM_FT
am_gather (const float *table, AM_UT idx, size_t vl)
{
  AM_UT byte_off = AM_UOP (vsll_vx) (idx, 2, vl); /* element index * 4 */
  return AM_FOP (vluxei32_v) (table, byte_off, vl);
}

/* cos (x) = cos_k*cosm1 (r) - sin_k*sin (r) + cos_k.  */
static inline __attribute__ ((always_inline)) AM_FT
am_cos_from_octant (AM_FT sin_k, AM_FT cos_k, AM_FT sin_r, AM_FT cosm1_r,
                    size_t vl)
{
  AM_FT t = AM_FMUL (cos_k, cosm1_r);
  AM_FT res = AM_FNMSV (t, sin_k, sin_r);
  return AM_FADD (res, cos_k);
}

/* y = { sin (r), cos (r) - 1 } for r = y*pi/4, where (y_hi, y_lo) is a
   double-float remainder in 4/pi units (sincos_eval).  */
static inline __attribute__ ((always_inline)) void
am_sincos_eval (AM_FT y_hi, AM_FT y_lo, AM_FT *sin_out, AM_FT *cosm1_out,
                size_t vl)
{
  /* corr = y_lo*pi4_hi + y_hi*pi4_lo ; r = corr + y_hi*pi4_hi.  */
  AM_FT corr = AM_FOP (vfmul_vf) (y_lo, AM_PI_OVER_4_HI, vl);
  corr = AM_FMACS (corr, AM_PI_OVER_4_LO, y_hi);
  AM_FT r = AM_FMACS (corr, AM_PI_OVER_4_HI, y_hi);
  AM_FT r2 = AM_FMUL (r, r);
  AM_FT r3 = AM_FMUL (r2, r);

  /* sin (r) = r + r^3 * P (r^2).  */
  AM_FT s = AM_FMACS (AM_BROADCAST (AM_SIN1), AM_SIN2, r2);
  s = AM_FMAC (r2, s, AM_BROADCAST (AM_SIN0));
  s = AM_FMAC (r3, s, r);

  /* Return cos (r) - 1, not cos (r), so that the angle-addition step below
     stays accurate around exact k*pi/4 values.  */
  AM_FT c = AM_FMACS (AM_BROADCAST (AM_COSM1_2), AM_COSM1_3, r2);
  c = AM_FMAC (r2, c, AM_BROADCAST (AM_COSM1_1));
  c = AM_FMAC (r2, c, AM_BROADCAST (AM_COSM1_0));
  c = AM_FMUL (c, r2);

  *sin_out = s;
  *cosm1_out = c;
}

/* cos (x) for the special domain: large_range_reduction + sin_cos_lookup +
   sincos_eval + angle addition (cos_fallback in the source).  */
static inline __attribute__ ((always_inline)) AM_FT
am_cos_fallback (AM_FT x, size_t vl)
{
  AM_UT ix = AM_RFTOU (x);

  /* x_e_m32 = (exponent field of x) - (127 + 32).  */
  AM_UT expo = AM_UOP (vsrl_vx) (ix, 23, vl);
  AM_IT x_e_m32 = AM_IOP (vadd_vx) (AM_RUTOI (expo), -159, vl);

  /* row = 3 + (x_e_m32 >> 3), i.e. the FOUR_OVER_PI row selected by the
     exponent: x_e_m32 = 8*row + offset.  */
  AM_IT row = AM_IOP (vsra_vx) (x_e_m32, 3, vl);
  row = AM_IOP (vadd_vx) (row, 3, vl);
  AM_UT off = AM_UOP (vand_vx) (AM_RITOU (row), 15, vl);
  off = AM_UOP (vsll_vx) (off, 2, vl); /* row * 4 */

  /* datablock = the four transposed table rows (see the port notes).  */
  AM_FT d0 = am_gather (arm_advsimd_cosf_four_over_pi, off, vl);
  AM_FT d1 = am_gather (arm_advsimd_cosf_four_over_pi, AM_UOP (vadd_vx) (off, 1, vl), vl);
  AM_FT d2 = am_gather (arm_advsimd_cosf_four_over_pi, AM_UOP (vadd_vx) (off, 2, vl), vl);
  AM_FT d3 = am_gather (arm_advsimd_cosf_four_over_pi, AM_UOP (vadd_vx) (off, 3, vl), vl);

  /* Rebuild x with a new exponent in [2^32, 2^40) so that the leading
     product only contributes multiples of 2^8: keep offset = x_e_m32 mod 8.  */
  AM_IT masked = AM_IOP (vand_vx) (x_e_m32, 7, vl);
  AM_IT added = AM_IOP (vadd_vx) (masked, 159, vl);
  AM_UT new_exponent = AM_UOP (vsll_vx) (AM_RITOU (added), 23, vl);

  /* new_ix = new_exponent | (sign (x) | mantissa (x)).  The source writes
     this as vbslq_f32 (v_u32 (0x80000000), x, unsigned_x_reduced), a per-bit
     select that copies bit 31 of x and every other bit of the rebuilt value;
     masking with 0x807fffff is the same operation (and what the SVE sibling
     of that file spells out).  */
  AM_UT signed_mantissa = AM_UOP (vand_vx) (ix, UINT32_C (0x807fffff), vl);
  AM_FT x_reduced
      = AM_RUTOF (AM_UOP (vor_vv) (new_exponent, signed_mantissa, vl));

  /* x_reduced ~= (k + y) * (pi/4), with k an integer and y a double-float.  */
  AM_FT ph_hi, ph_lo, pm_hi, pm_lo, pl_hi, pl_lo;
  am_two_prod (x_reduced, d0, &ph_hi, &ph_lo, vl);
  am_two_prod (x_reduced, d1, &pm_hi, &pm_lo, vl);
  am_two_prod (x_reduced, d2, &pl_hi, &pl_lo, vl);

  /* ph_hi is a multiple of 2^8, so only ph_lo + pm_hi can affect k mod 8.  */
  AM_FT sum_hi = AM_FADD (ph_lo, pm_hi);
  AM_FT kd = am_round_rint (sum_hi, vl);

  /* Remove the rounded integer and accumulate the rest as a double-float.  */
  AM_FT y_hi = AM_FADD (AM_FSUB (ph_lo, kd), pm_hi);
  AM_FT ym_hi, ym_lo;
  am_fast_two_sum (pm_lo, pl_hi, &ym_hi, &ym_lo, vl);
  /* The low part of x_reduced*d3 carries nothing meaningful: one fma is
     enough (y_l = pl_lo + x_reduced*d3).  */
  AM_FT y_l = AM_FMAC (x_reduced, d3, pl_lo);

  AM_FT y_h, y_low;
  am_fast_two_sum (y_hi, ym_hi, &y_h, &y_low, vl);
  y_low = AM_FADD (y_low, AM_FADD (ym_lo, y_l));

  /* octant = (int32) kd, kept as a bit pattern; kd is exactly integral.  */
  AM_UT octant = AM_RITOU (AM_FCVT_X (kd));

  /* lookup = { sin (k*pi/4), cos (k*pi/4) }.  */
  AM_UT kidx = AM_UOP (vand_vx) (octant, 7, vl);
  kidx = AM_UOP (vsll_vx) (kidx, 1, vl);
  AM_FT sin_k = am_gather (arm_advsimd_cosf_sincos_k_pi_over_4, kidx, vl);
  AM_FT cos_k
      = am_gather (arm_advsimd_cosf_sincos_k_pi_over_4, AM_UOP (vadd_vx) (kidx, 1, vl), vl);

  AM_FT sin_r, cosm1_r;
  am_sincos_eval (y_h, y_low, &sin_r, &cosm1_r, vl);
  return am_cos_from_octant (sin_k, cos_k, sin_r, cosm1_r, vl);
}

/* ---- special-domain tail (special_case in cosf.c) --------------------- */

/* Kept out of line exactly like the source's NOINLINE special_case, so the
   fast path stays a straight-line sequence.  */
static __attribute__ ((noinline, riscv_vector_cc)) AM_FT
am_cosf_special (AM_FT x, AM_FT y, AM_UT odd, AM_BT cmp, size_t vl)
{
  /* is_inf = vcageq_f32 (x, INFINITY): +-inf, false for NaN.  */
  AM_BT is_inf = AM_MOP (vmfge_vf) (AM_FABS (x), __builtin_inff (), vl);
  AM_FT large = am_cos_fallback (x, vl);
  /* large = vbslq_f32 (is_inf, NAN, large); the mask is a compare result, so
     the bitwise and the per-lane reading of vbslq_f32 agree here.  */
  large = AM_FOP (vmerge_vvm) (large, AM_BROADCAST (__builtin_nanf ("")),
                               is_inf, vl);
  AM_FT yy = AM_RUTOF (AM_UOP (vxor_vv) (AM_RFTOU (y), odd, vl));
  return AM_FOP (vmerge_vvm) (yy, large, cmp, vl);
}

/* ---- fast domain (the body of V_NAME_F1 (cos)) ------------------------ */
/* Reduction and cubic sin: returns sin (r) and hands back the odd-quadrant
   sign mask, the two outputs the source's fast region produces.  The sign is
   applied by the caller.  always_inline: it is inlined into the one entry
   body this cell keeps.  */
static inline __attribute__ ((always_inline)) AM_FT
am_cosf_hot_sin (AM_FT x, AM_UT *odd_out, size_t vl)
{
  /* n = rint (0.5 + x*inv_pi); odd = (n & 1) << 31.  n is kept as a float
     for the reduction, as in the source.

     The addend 0.5 is the dead operand here (the source spells this step as
     vfmaq_f32 (v_f32 (0.5), x, inv_pi)), so it takes the destination and x is
     only read: writing the same fused step as vfmacc keeps x intact for the
     reduction below, which consumes x three more times and would otherwise
     force a whole-group copy of it.  One rounding either way, same value.  */
  AM_FT nf = AM_FMACS (AM_BROADCAST (0.5f), AM_INV_PI, x);
  AM_IT ni = AM_FCVT_X (nf);
  AM_UT odd = AM_UOP (vsll_vx) (AM_RITOU (ni), 31, vl);
  AM_FT n = AM_FOP (vfsub_vf) (AM_FCVT_FX (ni), 0.5f, vl);

  /* r = x - n*pi_1 - n*pi_2 - n*pi_3, each step one fused op.  */
  AM_FT r = AM_FNMS (x, AM_PI_1, n);
  r = AM_FNMS (r, AM_PI_2, n);
  r = AM_FNMS (r, AM_PI_3, n);

  /* y = sin (r) = r + r^3 * P (r^2).  */
  AM_FT r2 = AM_FMUL (r, r);
  AM_FT r3 = AM_FMUL (r2, r);
  /* Horner: c0 + u*(c1 + u*(c2 + u*c3)).  Same coefficients, one product
     less, one extra level of dependency.  */
  AM_FT y = AM_FMACS (AM_BROADCAST (AM_COEF2), AM_COEF3, r2);
  y = AM_FMAC (r2, y, AM_BROADCAST (AM_COEF1));
  y = AM_FMAC (r2, y, AM_BROADCAST (AM_COEF0));
  y = AM_FMAC (r3, y, r);

  *odd_out = odd;
  return y;
}

/* Split entry: the ABI entry only computes the cold-lane mask and tail-calls
   one of the two bodies.  am_cosf_fast is a leaf, so it saves nothing but the
   callee-saved groups its own hot sequence writes; without the split the
   cold call site forces every value live at the branch to sit in a
   callee-saved group.  Price: one tail call on every call.  */
static __attribute__ ((noinline, riscv_vector_cc)) AM_FT
am_cosf_fast (AM_FT x, size_t vl)
{
  AM_UT odd;
  AM_FT y = am_cosf_hot_sin (x, &odd, vl);
  return AM_RUTOF (AM_UOP (vxor_vv) (AM_RFTOU (y), odd, vl));
}

/* Cold shell: non-leaf on purpose; only the cold lanes pay for the
   recomputation of the hot body.  */
static __attribute__ ((noinline, riscv_vector_cc)) AM_FT
am_cosf_cold (AM_FT x, AM_BT cmp, size_t vl)
{
  AM_UT odd;
  AM_FT y = am_cosf_hot_sin (x, &odd, vl);
  return am_cosf_special (x, y, odd, cmp, vl);
}

static inline __attribute__ ((always_inline)) AM_FT
am_cosf_core (AM_FT x, size_t vl)
{
  /* cmp = vcageq_f32 (x, range_val): |x| >= 0x1p20, false for NaN.  */
  AM_BT cmp = AM_MOP (vmfge_vf) (AM_FABS (x), AM_RANGE_VAL, vl);

  if (__builtin_expect (AM_ANY (cmp), 0))
    return am_cosf_cold (x, cmp, vl);
  return am_cosf_fast (x, vl);
}

__attribute__ ((riscv_vector_cc)) vfloat32m8_t
_ZGV8Nxv_cosf (vfloat32m8_t x)
{
  return am_cosf_core (x, __riscv_vsetvlmax_e32m8 ());
}
