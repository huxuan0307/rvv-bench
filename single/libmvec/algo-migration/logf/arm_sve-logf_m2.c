/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/aarch64/fpu/sve/logf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* arm_sve logf on RVV: VLA-nomask LMUL2 cell.

   Algorithm
   ---------
   The upstream SVE routine (sysdeps/aarch64/fpu/sve/logf.c) is binary32 end
   to end: the data block is float except the three bit masks, and every lane
   of the reduction and of the polynomial is float.  This cell therefore ports
   the source expression by expression -- no widening, no narrowing:

     uoff = asuint (x) - OFF;                     OFF = 0x3f2aaaab
     special = (uoff - LOWER) >= THRESH;          x < 2^-126 or x >= +inf
     u  = uoff & 0x007fffff;                      asfloat (u + OFF) = 1 + r
     n  = (int32_t) uoff >> 23;                   sign-extending shift
     r  = asfloat (u + OFF) - 1.0f;   r2 = r * r;
     p  = c2 + r*c1;  q = c4 + r*c3;  y = c6 + r*c5;
     p  = p + r2*c0;  q = q + r2*p;   y = y + r2*q;
     p  = r + n*LN2;  kernel = p + r2*y;

   The nine multiply-adds are fused (vfmacc), exactly like the upstream
   MLA/MLA_lane sequence, and the shift is the same signed shift, so the
   arithmetic of the fast lanes is bit-identical to the upstream routine.

   Vector structure and the flag contract
   --------------------------------------
   One entry, no mask argument, scalable: the entry takes the whole register
   group (SETVLMAX) and ignores the caller's vl.  The four LMUL cells are four
   self-contained translation units; only the 12 scalars and the 4-lane quad
   p_0135 of common/arm_sve/arm_sve-logf-tables.c are shared.

   The upstream special path evaluates the kernel on x * 2^23 for every
   special lane, and the natural SVE flags of that path do not match the libm
   logf state contract (a +-0 lane would raise NX instead of DZ, a negative
   lane NX instead of NV).  This cell keeps the upstream shape -- reduction,
   kernel, special-lane correction, bit-pattern selects -- but makes the
   exceptional lanes inert before the kernel: every lane outside the fast
   range is replaced by 1.0f, the exact fixed point of the kernel (r = 0, each
   multiply-add exact, result +0), and only the positive subnormal lanes are
   pre-scaled by TWO_2_23 first.  The kernel then evaluates the fast lanes and
   the subnormals (the latter with the masked LN2_23 correction), and the
   remaining results are merged back as bit patterns: 0xff800000 for +-0,
   0x7f800000 for +inf, 0x7fc00000 for the negative domain and for NaN.  No
   special lane ever enters a floating-point operation, so the only flag the
   kernel can raise is the NX of the positive finite lanes.

   DZ and NV cannot come from the kernel without appearing on lanes whose
   contract forbids them, so this cell raises them with two lane-masked
   probes: 1.0f / 0.0f raises DZ only on the +-0 lanes, 0.0f / 0.0f raises NV
   only on the negative-domain and signalling-NaN lanes, and every inactive
   lane evaluates 1.0f / 1.0f, which is exact.  The probe results are never
   stored; they are discarded with an empty asm statement.  The resulting
   state contract is the libm logf one: DZ for +-0, NV for x < 0 (including
   -inf) and for signalling NaN, NX for every other positive finite input
   except 1.0f, no flag for +inf and quiet NaN, the caller's sticky flags
   preserved, errno untouched, frm neither read nor written and no CSR access.

   Branching
   ---------
   The upstream entry takes the special path only when svptest_any finds a
   special lane.  This cell keeps that branch (vcpop on the same mask) and
   returns the bare kernel on the fast path; the special path is the inert
   substitution, the masked correction and the bit merges described above.

   Accuracy
   --------
   Constants, evaluation order and fused multiply-adds are the upstream ones,
   so the maximum error is the one the upstream comment states (3.34 ulp,
   debug case 0x1.557298p+0): inside the <= 3.5 ulp tier, not inside the
   strict <= 1.0 ulp tier.  Special values, the sign of zero and the flag
   classes are exact.
*/

#include <stdint.h>
#include <riscv_vector.h>

#include "../header/arm_sve-logf.h"

/* Upstream v_logf_inline: the reduction and the polynomial, on the bit word
   uoff = asuint (x) - OFF.  Fused multiply-adds keep the upstream (SVE MLA)
   roundings.  */
static inline __attribute__ ((always_inline)) vfloat32m2_t
logf_kernel (vuint32m2_t uoff, size_t vl)
{
  vuint32m2_t u = __riscv_vand_vx_u32m2 (uoff, 0x007fffffu, vl);
  vint32m2_t k = __riscv_vsra_vx_i32m2 (__riscv_vreinterpret_v_u32m2_i32m2 (uoff),
                                  23, vl);
  vfloat32m2_t n = __riscv_vfcvt_f_x_v_f32m2 (k, vl);
  u = __riscv_vadd_vx_u32m2 (u, arm_sve_logf_off, vl);
  vfloat32m2_t r = __riscv_vfsub_vf_f32m2 (__riscv_vreinterpret_v_u32m2_f32m2 (u),
                                    1.0f, vl);
  vfloat32m2_t r2 = __riscv_vfmul_vv_f32m2 (r, r, vl);
  vfloat32m2_t p = __riscv_vfmacc_vv_f32m2 (
      __riscv_vfmv_v_f_f32m2 (arm_sve_logf_c2, vl), r,
      __riscv_vfmv_v_f_f32m2 (arm_sve_logf_p0135[1], vl), vl);
  vfloat32m2_t q = __riscv_vfmacc_vv_f32m2 (
      __riscv_vfmv_v_f_f32m2 (arm_sve_logf_c4, vl), r,
      __riscv_vfmv_v_f_f32m2 (arm_sve_logf_p0135[2], vl), vl);
  vfloat32m2_t y = __riscv_vfmacc_vv_f32m2 (
      __riscv_vfmv_v_f_f32m2 (arm_sve_logf_c6, vl), r,
      __riscv_vfmv_v_f_f32m2 (arm_sve_logf_p0135[3], vl), vl);
  p = __riscv_vfmacc_vv_f32m2 (p, r2,
                                __riscv_vfmv_v_f_f32m2 (
                                    arm_sve_logf_p0135[0], vl), vl);
  q = __riscv_vfmacc_vv_f32m2 (q, r2, p, vl);
  y = __riscv_vfmacc_vv_f32m2 (y, r2, q, vl);
  p = __riscv_vfmacc_vv_f32m2 (r, n,
                                __riscv_vfmv_v_f_f32m2 (arm_sve_logf_ln2, vl),
                                vl);
  return __riscv_vfmacc_vv_f32m2 (p, r2, y, vl);
}

__attribute__ ((noinline, noclone, riscv_vector_cc)) vfloat32m2_t
_ZGV2Nxv_logf (vfloat32m2_t input)
{
  const size_t vl = __riscv_vsetvlmax_e32m2 ();
  vuint32m2_t ux = __riscv_vreinterpret_v_f32m2_u32m2 (input);
  vuint32m2_t uoff = __riscv_vsub_vx_u32m2 (ux, arm_sve_logf_off, vl);
  /* Upstream special test: (uoff - LOWER) >= THRESH as unsigned words.  */
  vbool16_t special = __riscv_vmsgeu_vx_u32m2_b16 (
      __riscv_vsub_vx_u32m2 (uoff, arm_sve_logf_lower, vl),
      arm_sve_logf_thresh, vl);

  /* log (1.0f) must return +0 in every rounding direction, but the
     reduction's 1.0f - 1.0f is -0 under the round-down direction.  Both
     return paths therefore select the +0 bit pattern on the lanes whose
     input word is 1.0f; the sign of the result never comes from an
     arithmetic operation, and frm is neither read nor written.  */
  vbool16_t is_one = __riscv_vmseq_vx_u32m2_b16 (ux, 0x3f800000u, vl);

  /* Fast path of the upstream entry: no special lane, bare kernel, but the
     inexactness probe still has to run (see the slow path for the reason).  */
  if (__riscv_vcpop_m_b16 (special, vl) == 0)
    {
      vfloat32m2_t one_f = __riscv_vfmv_v_f_f32m2 (1.0f, vl);
      vfloat32m2_t three_f = __riscv_vfmv_v_f_f32m2 (3.0f, vl);
      vfloat32m2_t nx_seed_f = __riscv_vfmerge_vfm_f32m2 (
          one_f, 0.1f, __riscv_vmnot_m_b16 (is_one, vl), vl);
      vfloat32m2_t flag_nx_f = __riscv_vfmul_vv_f32m2 (nx_seed_f, three_f, vl);
      __asm__ volatile ("" : : "vr" (flag_nx_f));
      vfloat32m2_t result = logf_kernel (uoff, vl);
      vuint32m2_t vb = __riscv_vreinterpret_v_f32m2_u32m2 (result);
      vb = __riscv_vmerge_vvm_u32m2 (vb,
                                      __riscv_vmv_v_x_u32m2 (0x00000000u, vl),
                                      is_one, vl);
      return __riscv_vreinterpret_v_u32m2_f32m2 (vb);
    }

  /* Class masks; integer compares only, so no exceptional lane is evaluated.
   */
  vuint32m2_t ax = __riscv_vand_vx_u32m2 (ux, 0x7fffffffu, vl);
  vbool16_t is_zero = __riscv_vmseq_vx_u32m2_b16 (ax, 0u, vl);
  vbool16_t is_nan = __riscv_vmsgtu_vx_u32m2_b16 (ax, 0x7f800000u, vl);
  vbool16_t is_pinf = __riscv_vmseq_vx_u32m2_b16 (ux, 0x7f800000u, vl);
  vbool16_t is_neg = __riscv_vmandn_mm_b16 (
      __riscv_vmandn_mm_b16 (
          __riscv_vmsgeu_vx_u32m2_b16 (ux, 0x80000000u, vl), is_zero, vl),
      is_nan, vl);
  vbool16_t is_snan = __riscv_vmandn_mm_b16 (
      is_nan,
      __riscv_vmsne_vx_u32m2_b16 (
          __riscv_vand_vx_u32m2 (ux, 0x00400000u, vl), 0u, vl),
      vl);
  vbool16_t is_sub = __riscv_vmandn_mm_b16 (
      __riscv_vmsltu_vx_u32m2_b16 (ux, 0x00800000u, vl), is_zero, vl);
  vbool16_t is_fast = __riscv_vmnot_m_b16 (special, vl);

  /* Flag probes: lane-masked, exact on every lane of another class, discarded.
   */
  vfloat32m2_t one = __riscv_vfmv_v_f_f32m2 (1.0f, vl);
  vfloat32m2_t pdz = __riscv_vfmerge_vfm_f32m2 (one, 0.0f, is_zero, vl);
  vfloat32m2_t pnv = __riscv_vfmerge_vfm_f32m2 (
      one, 0.0f, __riscv_vmor_mm_b16 (is_neg, is_snan, vl), vl);
  vfloat32m2_t flag_dz = __riscv_vfdiv_vv_f32m2 (one, pdz, vl);
  vfloat32m2_t flag_nv = __riscv_vfdiv_vv_f32m2 (pnv, pnv, vl);
  __asm__ volatile ("" : : "vr" (flag_dz));
  __asm__ volatile ("" : : "vr" (flag_nv));
  /* Inexact probe: log (x) is transcendental, hence never exactly
     representable for a binary32 argument, so every finite positive lane
     except x == 1.0f owes the inexact flag even when the kernel arithmetic
     happens to be exact (x = 2**k).  0.1f * 3.0f is inexact, 1.0f * 3.0f is
     exact, so the probe adds nothing but NX on the selected lanes.  */
  vbool16_t need_nx = __riscv_vmandn_mm_b16 (
      __riscv_vmor_mm_b16 (is_fast, is_sub, vl), is_one, vl);
  vfloat32m2_t three = __riscv_vfmv_v_f_f32m2 (3.0f, vl);
  vfloat32m2_t nx_seed = __riscv_vfmerge_vfm_f32m2 (one, 0.1f, need_nx, vl);
  vfloat32m2_t flag_nx = __riscv_vfmul_vv_f32m2 (nx_seed, three, vl);
  __asm__ volatile ("" : : "vr" (flag_nx));

  /* Upstream special path with the exceptional lanes made inert.  Fast lanes
     keep their own input (upstream evaluates the kernel on all lanes), positive
     subnormals enter pre-scaled by 2^23, every other special lane waits as the
     exact fixed point 1.0f.  */
  vfloat32m2_t psub = __riscv_vmerge_vvm_f32m2 (one, input, is_sub, vl);
  vfloat32m2_t xsub = __riscv_vfmul_vf_f32m2 (psub, arm_sve_logf_two_2_23, vl);
  vfloat32m2_t work = __riscv_vmerge_vvm_f32m2 (one, input, is_fast, vl);
  work = __riscv_vmerge_vvm_f32m2 (work, xsub, is_sub, vl);
  vfloat32m2_t acc = logf_kernel (
      __riscv_vsub_vx_u32m2 (__riscv_vreinterpret_v_f32m2_u32m2 (work),
                              arm_sve_logf_off, vl), vl);

  /* Upstream special_log: ln (2) * 23 for subnormals, then the bit-pattern
     selects for +-0 (-inf), +inf and the negative domain or NaN (qNaN).  */
  vfloat32m2_t ln2_term = __riscv_vfmerge_vfm_f32m2 (
      __riscv_vfmv_v_f_f32m2 (0.0f, vl), arm_sve_logf_ln2_23, is_sub, vl);
  acc = __riscv_vfadd_vv_f32m2 (acc, ln2_term, vl);
  vuint32m2_t vb = __riscv_vreinterpret_v_f32m2_u32m2 (acc);
  vb = __riscv_vmerge_vvm_u32m2 (vb,
                                  __riscv_vmv_v_x_u32m2 (0xff800000u, vl),
                                  is_zero, vl);
  vb = __riscv_vmerge_vvm_u32m2 (vb,
                                  __riscv_vmv_v_x_u32m2 (0x7f800000u, vl),
                                  is_pinf, vl);
  vb = __riscv_vmerge_vvm_u32m2 (
      vb, __riscv_vmv_v_x_u32m2 (0x7fc00000u, vl),
      __riscv_vmor_mm_b16 (is_neg, is_nan, vl), vl);
  vb = __riscv_vmerge_vvm_u32m2 (vb,
                                  __riscv_vmv_v_x_u32m2 (0x00000000u, vl),
                                  is_one, vl);
  return __riscv_vreinterpret_v_u32m2_f32m2 (vb);
}
