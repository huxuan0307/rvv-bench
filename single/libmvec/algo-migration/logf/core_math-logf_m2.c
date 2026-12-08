/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2023-2026 Alexei Sibidanov and Paul Zimmermann. */
/* Derived from CORE-MATH src/binary32/log/logf.c, commit f6c0c3704b636e511e896beb638288218a8d2425 */
/* Full license text: see ../LICENSES.md (core-math MIT section) */

/* Correctly-rounded binary32 natural logarithm, RVV VLA-nomask cell m2.

   Structure of this port
   ----------------------
   The upstream cr_logf() is a scalar binary32 routine whose per-lane work is
   purely local: an integer classification of the binary32 bit word, an integer
   subnormal normalisation, a 65-entry centre table indexed by the top 7
   mantissa bits, a quadratic fast path in binary64 and a Ziv-type refinement
   for the rare fast-path ambiguities.  Every one of those steps is elementwise,
   so one lane of this cell carries one upstream call and the four LMUL cells
   differ only in 2 register grouping.

   Per lane, in upstream order:
     1. classify the bit word (zero, +inf, NaN, negative domain, one, positive
        finite, subnormal) with integer compare/merge only, so no floating-point
        flag can be raised by the classification;
     2. normalise subnormals exactly with clz/shift on the integer word, exactly
        as upstream (n = clz(ux) - 8; ux <<= n; ux -= n << 23);
     3. build tz.f = (1 + m/2^23) * 2^correction from the mantissa bits and
        gather tr[j], tl[j] (j = (m + 2^16) >> 17) from the shared tables;
     4. evaluate z = tz.f*tr[j] - 1, z2 = z*z and
        r = ((e*ln2_hi + tl[j]) + z*b0) + z2*(b1 + z*b2) with the same statement
        order and the same non-fused operations as upstream;
     5. reproduce the upstream ambiguity test (float(r) versus float(r + d)) with
        two masked narrowing conversions, and only when some lane is ambiguous
        evaluate the refinement (polynomial c, low-order ln2 correction
        ln2_lo, tl[j]-tl[0], and the 64*dr nudge) and select it per lane;
     6. override the special lanes with binary32 bit patterns.

   State contract
   --------------
   The entry keeps every caller-visible FP state element: errno is never
   written, no CSR (frm/fcsr) is written, and the incoming sticky flags are
   preserved.  Note that this source floats errno (ERANGE/EDOM) only when
   CORE-MATH is built with -DCORE_MATH_SUPPORT_ERRNO; the harness contract is
   the libmvec one (return value + FP flags, errno untouched), so errno stays
   exactly as the caller left it.

   Flag contract
   -------------
   Every flag is raised by an actual floating-point operation on the lanes that
   are contractually allowed to raise it:
     - division by zero (+-0 inputs): 1.0f/0.0f, masked to the zero lanes;
     - invalid (negative finite/-inf, signalling NaN): 0.0f/0.0f, masked to
       those lanes only;
     - inexact (every other positive finite input, 1.0 excepted): the narrowing
       conversion of r is already inexact for those lanes, and the explicit
       squared binary64 multiply probe below raises NX also for the power-of-two
       lanes where the narrowing happens to be exact;
     - 1.0 returns the exact bit pattern 0x00000000 and raises no flag; +inf,
       NaN and -0 lanes are substituted by 1.0 before the arithmetic, so those
       lanes raise no flag from the kernel itself (RVV masks FP exceptions on
       inactive lanes, and the substituted value is an exact fixed point of the
       kernel).  The probes are named flag_* and their results are discarded on
       purpose (asm volatile "vr" sinks): they exist only for their flags.
   The special returns are binary32 bit patterns (0xff800000, 0x7f800000,
   0x00000000, 0x7fc00000), never floating-point constants that would depend on
   the narrowing rounding mode.

   Deviation note
   --------------
   Upstream's as_special() raises FE_INVALID for negative inputs only through
   0.0f/0.0f and returns that NaN; it also returns x+x for NaN inputs, which can
   propagate the payload and can raise FE_INVALID for signalling NaNs.  This
   port returns a canonical quiet NaN bit pattern and raises FE_INVALID only for
   signalling NaN as required by the directed flag contract.  That is the only
   deviation; it is registered in the header special-path table.
*/

#include "../header/core_math-logf.h"

#include <stdint.h>
#include <riscv_vector.h>

/* One lane group of 8 binary32 results per call; vl is always VLMAX. */
static inline vfloat32m2_t
cml_logf_kernel (vfloat32m2_t input, size_t vl)
{
  /* ---- 1. integer classification of the binary32 bit word ---- */
  vuint32m2_t ix = __riscv_vreinterpret_v_f32m2_u32m2 (input);
  vuint32m2_t ab = __riscv_vand_vx_u32m2 (ix, 0x7fffffffu, vl);
  vbool16_t zm = __riscv_vmseq_vx_u32m2_b16 (ab, 0u, vl);
  vbool16_t nan_m = __riscv_vmsgtu_vx_u32m2_b16 (ab, 0x7f800000u, vl);
  vbool16_t pinf_m = __riscv_vmseq_vx_u32m2_b16 (ix, 0x7f800000u, vl);
  vbool16_t neg_m = __riscv_vmsne_vx_u32m2_b16
      (__riscv_vand_vx_u32m2 (ix, 0x80000000u, vl), 0u, vl);
  vbool16_t fin_m = __riscv_vmsltu_vx_u32m2_b16 (ab, 0x7f800000u, vl);
  vbool16_t one_m = __riscv_vmseq_vx_u32m2_b16 (ix, 0x3f800000u, vl);
  vbool16_t not_neg = __riscv_vmnot_m_b16 (neg_m, vl);
  vbool16_t not_nan = __riscv_vmnot_m_b16 (nan_m, vl);
  vbool16_t not_zm = __riscv_vmnot_m_b16 (zm, vl);
  vbool16_t not_one = __riscv_vmnot_m_b16 (one_m, vl);
  /* positive finite including +-0 and subnormals */
  vbool16_t pos_m = __riscv_vmand_mm_b16 (not_neg, fin_m, vl);
  /* positive finite and non-zero */
  vbool16_t nz_m = __riscv_vmand_mm_b16 (pos_m, not_zm, vl);
  /* generic lanes: positive finite, non-zero and not 1.0 (the NX domain) */
  vbool16_t gen_m = __riscv_vmand_mm_b16 (nz_m, not_one, vl);
  vbool16_t sub_m = __riscv_vmand_mm_b16
      (nz_m, __riscv_vmsltu_vx_u32m2_b16 (ab, 0x00800000u, vl), vl);
  /* negative domain: negative finite and -inf (FE_INVALID inputs) */
  vbool16_t negdom_m = __riscv_vmand_mm_b16
      (neg_m, __riscv_vmand_mm_b16 (not_nan, not_zm, vl), vl);
  /* signalling NaN: quiet bit (bit 22) clear */
  vbool16_t snan_m = __riscv_vmand_mm_b16
      (nan_m, __riscv_vmseq_vx_u32m2_b16
       (__riscv_vand_vx_u32m2 (ix, 0x00400000u, vl), 0u, vl), vl);
  vbool16_t nv_m = __riscv_vmor_mm_b16 (negdom_m, snan_m, vl);

  /* ---- 2. exact integer normalisation of subnormals (upstream 103-105) ---- */
  vuint32m2_t nsh = __riscv_vsub_vx_u32m2
      (__riscv_vclz_v_u32m2 (ix, vl), 8u, vl);
  nsh = __riscv_vmerge_vvm_u32m2
      (__riscv_vmv_v_x_u32m2 (0u, vl), nsh, sub_m, vl);
  vuint32m2_t nw = __riscv_vsub_vv_u32m2
      (__riscv_vsll_vv_u32m2 (ix, nsh, vl),
       __riscv_vsll_vx_u32m2 (nsh, 23u, vl), vl);
  /* every non-generic lane is replaced by 1.0, an exact fixed point of the
     kernel (r == 0, no flag); the special results are merged in later */
  nw = __riscv_vmerge_vxm_u32m2
      (nw, 0x3f800000u, __riscv_vmnot_m_b16 (nz_m, vl), vl);

  /* ---- 3. mantissa / centre index / exponent and the two table gathers ---- */
  vuint32m2_t mant = __riscv_vand_vx_u32m2 (nw, 0x007fffffu, vl);
  vuint32m2_t jv = __riscv_vsrl_vx_u32m2
      (__riscv_vadd_vx_u32m2 (mant, 0x00010000u, vl), 17u, vl);
  vint32m2_t ev = __riscv_vsub_vx_i32m2
      (__riscv_vsra_vx_i32m2
       (__riscv_vreinterpret_v_u32m2_i32m2 (nw), 23, vl), 127, vl);
  vuint64m4_t m64 = __riscv_vwcvtu_x_x_v_u64m4 (mant, vl);
  vuint64m4_t tzu = __riscv_vor_vx_u64m4
      (__riscv_vsll_vx_u64m4 (m64, 29, vl), 0x3ff0000000000000ull, vl);
  vfloat64m4_t tzf =
      __riscv_vreinterpret_v_u64m4_f64m4 (tzu);
  /* vloxei64 indices are byte offsets from the base pointer (8 bytes/entry) */
  vuint64m4_t idx = __riscv_vsll_vx_u64m4
      (__riscv_vwcvtu_x_x_v_u64m4 (jv, vl), 3, vl);
  vfloat64m4_t trj = __riscv_vloxei64_v_f64m4
      (&core_math_logf_tr[0], idx, vl);
  vfloat64m4_t tlj = __riscv_vloxei64_v_f64m4
      (&core_math_logf_tl[0], idx, vl);

  /* ---- 4. upstream reduction and quadratic fast path (upstream 111-112) ---- */
  vfloat64m4_t one_d = __riscv_vfmv_v_f_f64m4 (1.0, vl);
  vfloat64m4_t z = __riscv_vfsub_vv_f64m4
      (__riscv_vfmul_vv_f64m4 (tzf, trj, vl), one_d, vl);
  vfloat64m4_t z2 = __riscv_vfmul_vv_f64m4 (z, z, vl);
  vfloat64m4_t ed = __riscv_vfwcvt_f_x_v_f64m4 (ev, vl);
  vfloat64m4_t eln2 = __riscv_vfmul_vf_f64m4
      (ed, 0x1.62e42fefa39efp-1, vl);
  vfloat64m4_t s1 = __riscv_vfadd_vv_f64m4 (eln2, tlj, vl);
  vfloat64m4_t s2 = __riscv_vfmul_vf_f64m4
      (z, core_math_logf_b[0], vl);
  vfloat64m4_t s3 = __riscv_vfadd_vv_f64m4 (s1, s2, vl);
  vfloat64m4_t s4 = __riscv_vfadd_vf_f64m4
      (__riscv_vfmul_vf_f64m4 (z, core_math_logf_b[2], vl),
       core_math_logf_b[1], vl);
  vfloat64m4_t r = __riscv_vfadd_vv_f64m4
      (s3, __riscv_vfmul_vv_f64m4 (z2, s4, vl), vl);

  /* ---- 5. ambiguity test; masked ops, compare AND gen_m ---- */
  vfloat32m2_t ub32 = __riscv_vfncvt_f_f_w_f32m2_m (gen_m, r, vl);
  vfloat64m4_t dv = __riscv_vfmv_v_f_f64m4 (0x1.f06p-33, vl);
  vfloat64m4_t rp = __riscv_vfadd_vv_f64m4_m (gen_m, r, dv, vl);
  vfloat32m2_t lb32 = __riscv_vfncvt_f_f_w_f32m2_m (gen_m, rp, vl);
  vfloat64m4_t ub64 = __riscv_vfwcvt_f_f_v_f64m4_m (gen_m, ub32, vl);
  vfloat64m4_t lb64 = __riscv_vfwcvt_f_f_v_f64m4_m (gen_m, lb32, vl);
  vbool16_t amb_m = __riscv_vmand_mm_b16
      (gen_m, __riscv_vmfne_vv_f64m4_b16_m (gen_m, ub64, lb64, vl), vl);
  vuint32m2_t res = __riscv_vreinterpret_v_f32m2_u32m2 (ub32);
  if (__riscv_vcpop_m_b16 (amb_m, vl) != 0)
    {
      /* ---- 5b. Ziv refinement (upstream 115-129) ---- */
      vfloat64m4_t p1 = __riscv_vfadd_vf_f64m4
          (__riscv_vfmul_vf_f64m4 (z, core_math_logf_c[1], vl),
           core_math_logf_c[0], vl);
      vfloat64m4_t p2 = __riscv_vfadd_vf_f64m4
          (__riscv_vfmul_vf_f64m4 (z, core_math_logf_c[3], vl),
           core_math_logf_c[2], vl);
      vfloat64m4_t p3 = __riscv_vfadd_vf_f64m4
          (__riscv_vfmul_vf_f64m4 (z, core_math_logf_c[5], vl),
           core_math_logf_c[4], vl);
      vfloat64m4_t p4 = __riscv_vfadd_vv_f64m4
          (p3, __riscv_vfmul_vf_f64m4 (z2, core_math_logf_c[6], vl), vl);
      vfloat64m4_t p5 = __riscv_vfadd_vv_f64m4
          (p2, __riscv_vfmul_vv_f64m4 (z2, p4, vl), vl);
      vfloat64m4_t p6 = __riscv_vfadd_vv_f64m4
          (p1, __riscv_vfmul_vv_f64m4 (z2, p5, vl), vl);
      vfloat64m4_t f = __riscv_vfmul_vv_f64m4 (z2, p6, vl);
      /* |x-1| < 2^-10 selects the cheap refined result z + f */
      vuint32m2_t xs_bits = __riscv_vmerge_vxm_u32m2
          (ix, 0x3f800000u, __riscv_vmnot_m_b16 (nz_m, vl), vl);
      vfloat32m2_t xs =
          __riscv_vreinterpret_v_u32m2_f32m2 (xs_bits);
      vfloat32m2_t dif = __riscv_vfsub_vf_f32m2 (xs, 1.0f, vl);
      vbool16_t sm1 = __riscv_vmfgt_vf_f32m2_b16 (dif, -0x1p-10f, vl);
      vbool16_t sm2 = __riscv_vmflt_vf_f32m2_b16 (dif, 0x1p-10f, vl);
      vbool16_t small_m = __riscv_vmand_mm_b16 (sm1, sm2, vl);
      /* f -= ln2_lo*e; f += z; f += tl[j] - tl[0] */
      vfloat64m4_t f2 = __riscv_vfsub_vv_f64m4
          (f, __riscv_vfmul_vf_f64m4 (ed, 0x1.0ca86c3898dp-49, vl), vl);
      f2 = __riscv_vfadd_vv_f64m4 (f2, z, vl);
      vfloat64m4_t tl0v = __riscv_vfmv_v_f_f64m4
          (core_math_logf_tl[0], vl);
      f2 = __riscv_vfadd_vv_f64m4
          (f2, __riscv_vfsub_vv_f64m4 (tlj, tl0v, vl), vl);
      vfloat64m4_t elo = __riscv_vfmul_vf_f64m4
          (ed, 0x1.62e42fefa3ap-1, vl);
      vfloat64m4_t r2 = __riscv_vfadd_vv_f64m4 (elo, f2, vl);
      /* 64*dr nudge when the low 28 bits of r are zero (upstream 126-129) */
      vuint64m4_t rb =
          __riscv_vreinterpret_v_f64m4_u64m4 (r2);
      vbool16_t low_m = __riscv_vmseq_vx_u64m4_b16
          (__riscv_vand_vx_u64m4 (rb, 0xfffffffull, vl), 0u, vl);
      vfloat64m4_t dr = __riscv_vfadd_vv_f64m4
          (__riscv_vfsub_vv_f64m4 (elo, r2, vl), f2, vl);
      vfloat64m4_t r3 = __riscv_vfadd_vv_f64m4
          (r2, __riscv_vfmul_vf_f64m4 (dr, 64.0, vl), vl);
      r2 = __riscv_vmerge_vvm_f64m4 (r2, r3, low_m, vl);
      vfloat64m4_t refd = __riscv_vmerge_vvm_f64m4
          (r2, __riscv_vfadd_vv_f64m4 (z, f, vl), small_m, vl);
      vfloat32m2_t ref32 = __riscv_vfncvt_f_f_w_f32m2_m
          (amb_m, refd, vl);
      res = __riscv_vmerge_vvm_u32m2
          (res, __riscv_vreinterpret_v_f32m2_u32m2 (ref32), amb_m, vl);
    }

  /* ---- 6. special lanes: binary32 bit patterns, one merge per class ---- */
  res = __riscv_vmerge_vxm_u32m2 (res, 0x00000000u, one_m, vl);
  res = __riscv_vmerge_vxm_u32m2 (res, 0xff800000u, zm, vl);
  res = __riscv_vmerge_vxm_u32m2 (res, 0x7f800000u, pinf_m, vl);
  res = __riscv_vmerge_vxm_u32m2 (res, 0x7fc00000u, nan_m, vl);
  res = __riscv_vmerge_vxm_u32m2 (res, 0x7fc00000u, negdom_m, vl);

  /* ---- explicit flag probes: results are discarded, only flags matter ---- */
  vfloat32m2_t one_f = __riscv_vfmv_v_f_f32m2 (1.0f, vl);
  vfloat64m4_t nxin_d = __riscv_vfwcvt_f_f_v_f64m4
      (__riscv_vmerge_vvm_f32m2 (one_f, input, gen_m, vl), vl);
  vfloat64m4_t nxm1_d = __riscv_vmerge_vvm_f64m4
      (one_d, __riscv_vfmv_v_f_f64m4 (0x1.0000000000001p+0, vl),
       gen_m, vl);
  vfloat64m4_t nxm2_d = __riscv_vmerge_vvm_f64m4
      (one_d, __riscv_vfmv_v_f_f64m4 (0x1.0000000000001p+0, vl),
       gen_m, vl);
  vfloat64m4_t nxp_d = __riscv_vfmul_vv_f64m4
      (nxin_d, nxm1_d, vl);
  vfloat64m4_t flag_nx = __riscv_vfmul_vv_f64m4
      (nxp_d, nxm2_d, vl);
  vfloat32m2_t flag_dz = __riscv_vfdiv_vv_f32m2
      (one_f, __riscv_vfmerge_vfm_f32m2 (one_f, 0.0f, zm, vl), vl);
  vfloat32m2_t flag_nv = __riscv_vfdiv_vv_f32m2
      (__riscv_vfmerge_vfm_f32m2 (one_f, 0.0f, nv_m, vl),
       __riscv_vfmerge_vfm_f32m2 (one_f, 0.0f, nv_m, vl), vl);
  __asm__ volatile ("" : : "vr" (flag_nx));
  __asm__ volatile ("" : : "vr" (flag_dz));
  __asm__ volatile ("" : : "vr" (flag_nv));
  return __riscv_vreinterpret_v_u32m2_f32m2 (res);
}

__attribute__ ((noinline, noclone, riscv_vector_cc))
vfloat32m2_t _ZGV2Nxv_logf (vfloat32m2_t input)
{
  size_t vl = __riscv_vsetvlmax_e32m2 ();
  return cml_logf_kernel (input, vl);
}
