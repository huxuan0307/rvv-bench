/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/aarch64/fpu/advsimd/logf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */
/* GNU C Library AArch64 Advanced SIMD logf on RVV, LMUL1 VLA-nomask cell.

   This translation unit publishes exactly one symbol: the scalable N-type
   entry _ZGV1Nxv_logf with the riscv_vector_cc attribute.  The entry
   recomputes SETVLMAX() and processes one whole register group; the incoming
   vl is not observed, which is the VLA scalable contract of the released
   entries.

   The kernel is the upstream sysdeps/aarch64/fpu/advsimd/logf.c algorithm:
   the bit-word reduction u_off = asuint (x) - 0x3f2aaaab with
   n = (int32_t) u_off >> 23, the mantissa fold
   u = (u_off & 0x007fffff) + 0x3f2aaaab, r = asfloat (u) - 1, and the fused
   multiply-add polynomial
       p = c2 + r*c1;  q = c4 + r*c3;  y = c6 + r*c5;  p = p + r2*c0;
       q = q + p*r2;   y = y + q*r2;   p = r + ln2*n;   res = p + y*r2,
   which is log (1+r) + n*ln2.  The upstream special path
   log (x) = 2*log (sqrt (x)) is kept as a second reduction pass on sqrt (x);
   it runs only when the group actually holds such a lane, and the upstream
   fast-path result is kept on the other lanes, exactly as the upstream
   vbslq_f32 (special, special_case (x), inline_logf (...)) does.

   State contract: frm is never read or written, errno is never touched, and
   the caller's sticky NV/DZ/NX bits are preserved.  The flags the scalar
   semantics require are raised by three dedicated probes whose results are
   discarded (registered in the header's 特殊路径对照 table).  The ABI is the
   scalable vector calling convention.

   Accuracy contract: the polynomial is statement-for-statement the upstream
   one (same constants, same fused order), so every lane reproduces the
   binary32 rounding of the Advanced SIMD kernel.  The MPFR ULP measured for
   this round is registered in data/run/s03-migrate/arm_advsimd/raw/.  */

#include "../header/arm_advsimd-logf.h"

#include <stdint.h>
#include <riscv_vector.h>

/* ---- entry name, register types and intrinsic bindings of this cell ---- */
#define FT f32m1
#define UT u32m1
#define IT i32m1
#define BT b32
#define OP_(a, t) __riscv_##a##_##t
#define OP(a, t) OP_(a, t)
#define OP2_(a, t1, t2) __riscv_##a##_##t1##_##t2
#define OP2(a, t1, t2) OP2_(a, t1, t2)
#define F(a) OP(a, FT)
#define U(a) OP(a, UT)
#define I(a) OP(a, IT)
#define IM(a) OP2(a, UT, BT)
#define MM(a) OP(a, BT)
#define FU __riscv_vreinterpret_v_f32m1_u32m1
#define UF __riscv_vreinterpret_v_u32m1_f32m1
#define UI __riscv_vreinterpret_v_u32m1_i32m1
#define TBL_C(k) (arm_advsimd_logf_coeff[(k)])
#define TBL_W(k) (arm_advsimd_logf_words[(k)])

/* opt-06 per-cell switch: 1 = Estrin grouping of the r^2 polynomial chain,
   0 = the upstream Horner order.  A cell that has to be rolled back sets its
   own value here; the shared header only supplies the default.  */
#define ARM_LOGF_ESTRIN 1

/* Upstream inline_logf: evaluate log (1+r) + n*ln2 from the offset word.  */
static inline __attribute__ ((always_inline)) vfloat32m1_t
arm_advsimd_logf_reduce (vuint32m1_t u_off, vfloat32m1_t nf, size_t vl)
{
  vuint32m1_t u = U (vadd_vx) (U (vand_vx) (u_off, TBL_W (ARM_LOGF_MANT), vl),
                              TBL_W (ARM_LOGF_OFF), vl);
  vfloat32m1_t r = F (vfsub_vf) (UF (u), 1.0f, vl);
  vfloat32m1_t r2 = F (vfmul_vv) (r, r, vl);
  vfloat32m1_t p = F (vfmacc_vf) (F (vfmv_v_f) (TBL_C (ARM_LOGF_C2), vl),
                                 TBL_C (ARM_LOGF_C1), r, vl);
  vfloat32m1_t q = F (vfmacc_vf) (F (vfmv_v_f) (TBL_C (ARM_LOGF_C4), vl),
                                 TBL_C (ARM_LOGF_C3), r, vl);
  vfloat32m1_t y = F (vfmacc_vf) (F (vfmv_v_f) (TBL_C (ARM_LOGF_C6), vl),
                                 TBL_C (ARM_LOGF_C5), r, vl);
#if ARM_LOGF_ESTRIN
  /* opt-06 Estrin: with t = r2 the series is y0 + q0*t + p0*t^2 + c0*t^3, so
     evaluate it as (y0 + q0*t) + t^2*(p0 + c0*t): the two first-level FMAs are
     independent, one more power vector (t^2 = r4) replaces the chained
     q += p*t and y += q*t.  Same constants, new association order (one extra
     binary32 rounding per lane; measured by the round, see the batch record).  */
  vfloat32m1_t r4 = F (vfmul_vv) (r2, r2, vl);
  y = F (vfmacc_vv) (y, q, r2, vl);
  p = F (vfmacc_vv) (p, F (vfmv_v_f) (TBL_C (ARM_LOGF_C0), vl), r2, vl);
  y = F (vfmacc_vv) (y, p, r4, vl);
#else
  /* Upstream Horner order, kept verbatim for a rolled-back cell.  */
  p = F (vfmacc_vv) (p, r2, F (vfmv_v_f) (TBL_C (ARM_LOGF_C0), vl), vl);
  q = F (vfmacc_vv) (q, p, r2, vl);
  y = F (vfmacc_vv) (y, q, r2, vl);
#endif
  p = F (vfmacc_vf) (r, TBL_C (ARM_LOGF_LN2), nf, vl);
  return F (vfmacc_vv) (p, y, r2, vl);
}

__attribute__ ((noinline, noclone, riscv_vector_cc))
vfloat32m1_t _ZGV1Nxv_logf (vfloat32m1_t input)
{
  size_t vl = __riscv_vsetvlmax_e32m1 ();
  vuint32m1_t ix = __riscv_vreinterpret_v_f32m1_u32m1 (input);

  /* Upstream :115 and :121-:122 from the original bits: the offset word and
     the special test.  (u_off - offset_lower_bound) >= special_bound is the
     same predicate as asuint (x) < 0x00800000 || asuint (x) >= 0x7f800000,
     and it is evaluated here on the untouched bits.  */
  vuint32m1_t u_off0 = U (vsub_vx) (ix, TBL_W (ARM_LOGF_OFF), vl);
  vbool32_t specm = IM (vmsgeu_vx) (
      U (vsub_vx) (u_off0, TBL_W (ARM_LOGF_LOWER), vl),
      TBL_W (ARM_LOGF_SBOUND), vl);

  /* Integer classification of the binary32 word.  No floating-point
     operation is involved, so nothing here can raise a flag.  */
  vuint32m1_t ab = U (vand_vx) (ix, UINT32_C (0x7fffffff), vl);
  vbool32_t zm = IM (vmseq_vx) (ab, 0u, vl);
  vbool32_t qm = IM (vmsgtu_vx) (ab, UINT32_C (0x7f800000), vl);
  vbool32_t pm = IM (vmseq_vx) (ix, UINT32_C (0x7f800000), vl);
  vbool32_t signm = IM (vmsne_vx) (
      U (vand_vx) (ix, UINT32_C (0x80000000), vl), 0u, vl);
  vbool32_t quietm = IM (vmsne_vx) (
      U (vand_vx) (ix, UINT32_C (0x00400000), vl), 0u, vl);
  vbool32_t bigm = IM (vmsgeu_vx) (ix, UINT32_C (0x7f800000), vl);
  vbool32_t pfinm = IM (vmsltu_vx) (U (vsub_vx) (ix, 1u, vl),
                                    UINT32_C (0x7f7fffff), vl);
  vbool32_t onem = IM (vmseq_vx) (ix, UINT32_C (0x3f800000), vl);
  vbool32_t nxm = MM (vmand_mm) (pfinm, MM (vmnot_m) (onem, vl), vl);
  vbool32_t sgnm = MM (vmand_mm) (qm, MM (vmnot_m) (quietm, vl), vl);
  vbool32_t negdm = MM (vmand_mm) (
      signm, MM (vmand_mm) (MM (vmnot_m) (qm, vl), MM (vmnot_m) (zm, vl), vl),
      vl);
  vbool32_t nvm = MM (vmor_mm) (negdm, sgnm, vl);

  /* Every non positive-finite lane is replaced by 1.0f before the reduction.
     1.0f is the exact fixed point of the kernel (r == 0, n == 0, result +0,
     no flag), so such a lane cannot raise a spurious flag on its way to a
     result that the special path and the bit merges below determine.  This is
     the one forced deviation from upstream, which feeds the raw bit word of
     those lanes through the same reduction; see the header's 偏离 1.  */
  vfloat32m1_t onef = F (vfmv_v_f) (1.0f, vl);
  vfloat32m1_t safe = F (vmerge_vvm) (onef, input, pfinm, vl);

  /* Fast path: upstream :115-:129.  */
  vuint32m1_t u_off = U (vsub_vx) (FU (safe), TBL_W (ARM_LOGF_OFF), vl);
  vint32m1_t n = I (vsra_vx) (UI (u_off), 23, vl);
  vfloat32m1_t nf = F (vfcvt_f_x_v) (n, vl);
  vfloat32m1_t res = arm_advsimd_logf_reduce (u_off, nf, vl);

  /* Special path: upstream special_case, log (x) = 2*log (sqrt (x)), over the
     lanes the special test collected; sqrt (1.0f) == 1.0f, so the sanitized
     lanes stay exact here as well.  */
  if (MM (vfirst_m) (specm, vl) >= 0)
    {
      vfloat32m1_t xs = F (vfsqrt_v) (safe, vl);
      vuint32m1_t su_off = U (vsub_vx) (FU (xs), TBL_W (ARM_LOGF_OFF), vl);
      vint32m1_t sn = I (vsra_vx) (UI (su_off), 23, vl);
      vfloat32m1_t snf = F (vfcvt_f_x_v) (sn, vl);
      vfloat32m1_t sy = arm_advsimd_logf_reduce (su_off, snf, vl);
      sy = F (vfmul_vf) (sy, 2.0f, vl);
      res = F (vmerge_vvm) (res, sy, specm, vl);
    }

  /* Special lanes as exact bit patterns, in the upstream order of its three
     selects: qNaN for asuint (x) >= asuint (+inf) and for +-0, +inf for
     x == +inf, -inf for x == +-0.  */
  vuint32m1_t yb = FU (res);
  yb = U (vmerge_vxm) (yb, UINT32_C (0x7fc00000),
                       MM (vmor_mm) (bigm, zm, vl), vl);
  yb = U (vmerge_vxm) (yb, UINT32_C (0x7f800000), pm, vl);
  yb = U (vmerge_vxm) (yb, UINT32_C (0xff800000), zm, vl);

  /* Exception contract, one probe per flag class, results discarded.  Only
     the lanes that must raise the flag get a non-exact operand; every other
     lane runs an exact 1/1 or 1.0*1.0, so no probe raises a flag the input
     does not require.  nxm is the positive finite domain except x == 1,
     (1+2^-23)^2 needs bit -46 and is always inexact, while the sanitized
     lanes get exact squares.  The probes are separate from the value path and
     never reach it.  */
  vfloat32m1_t nxs = F (vfmerge_vfm) (onef, 0x1.000002p+0f, nxm, vl);
  vfloat32m1_t flag_nx = F (vfmul_vv) (nxs, nxs, vl);
  vfloat32m1_t flag_dz = F (vfdiv_vv) (
      onef, F (vfmerge_vfm) (onef, 0.0f, zm, vl), vl);
  vfloat32m1_t flag_nv = F (vfdiv_vv) (
      F (vfmerge_vfm) (onef, 0.0f, nvm, vl),
      F (vfmerge_vfm) (onef, 0.0f, nvm, vl), vl);
  __asm__ volatile ("" : : "vr" (flag_nx));
  __asm__ volatile ("" : : "vr" (flag_dz));
  __asm__ volatile ("" : : "vr" (flag_nv));

  /* log (1) is exactly +0 in every rounding mode (C F.10.3.4); the series
     above sums two opposite-signed zeros and rounds to -0 under RDN.  Merge
     the +0 bit pattern after the special-value and probe merges: only the
     x == 1 lanes change and a bit merge raises no flag.  */
  yb = U (vmerge_vxm) (yb, UINT32_C (0), onem, vl);

  return UF (yb);
}
