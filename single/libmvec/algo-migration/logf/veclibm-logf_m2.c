/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2023-2025 Rivos Inc. */
/* Derived from veclibm include/rvvlm_logD.inc.h (F_VER2, RVVLM_LOGD_ATANH) */
/* Full license text: see ../LICENSES.md  (MIT) */

/* veclibm natural logarithm (2*atanh form) converted from binary64 to a
   binary32 LMUL=2 VLA-nomask cell.

   This translation unit publishes exactly one symbol: the scalable N-type
   entry _ZGV2Nxv_logf with the riscv_vector_cc attribute.  The entry
   recomputes SETVLMAX() and produces the whole register group, which is the
   VLA scalable contract of the released entries (no vl argument, no mask).

   Source algorithm, kept operation for operation from upstream
   rvvlm_logD.inc.h:180-282 (F_VER2 == RVVLM_LOGD_ATANH):
     n = ((bits(vx) >> 15) + 0x96) >> 8 - 127       exponent, :204-207
     X = bits(vx) - (n << 23)                       X in [0.707, 1.414), :208
     n -= n_adjust                                  denormal fix-up, :209
     r = 2(X-1)/(X+1) + residual                    DIV_N1D2, :212-219
     log(X) = r + r^3 P(r^2)                        :221-238
     log(vx) = n ln2 + r + r^3 P(r^2)               two-sum, :244-271
   The binary64 -> binary32 conversion keeps the range reduction, the Newton
   residual chain, the special-value substitution and the merge order; only
   the polynomial is regrouped as a plain degree-6 Horner chain in s = r^2
   (the f64 r^6 split has no binary32 counterpart, it would underflow), with
   the seven upstream coefficients taken as their binary32 roundings; see
   header/veclibm-logf.h.  No operation runs in binary64 and no value is
   truncated after a binary64 evaluation.

   State contract (acceptance spec section 5): frm is never read nor written,
   no CSR is touched, errno is never referenced and the caller's sticky flags
   are preserved.  The flags the binary32 contract requires are raised by the
   arithmetic itself:
     +-0                    -> -inf and DZ            (:19-20, flag_dz probe)
     negative / -inf / sNaN -> canonical qNaN, NV     (:16-17, flag_nv probe)
     +inf                   -> +inf
     qNaN                   -> quiet NaN
     positive subnormal     -> 2^64 pre-scale, then NX (:28-31)
     positive finite        -> NX; x == 1.0 -> +0 and no flag
   DZ and NV cannot come out of the numeric path, because every lane that
   needs them is replaced by 1.0f, the exact fixed point of the kernel; the
   two probes that raise them are masked down to exactly those lanes and
   their results are discarded.

   Accuracy contract: 0.54 ULP worst case over the binary32 domain.  The
   derivation and the measured distribution are recorded in the source
   diagnostic notes under data/run/s03-migrate/veclibm/raw/.  */

#include "../header/veclibm-logf.h"

#include <stdint.h>
#include <riscv_vector.h>

/* ---- entry name, register types and intrinsic bindings of this cell ---- */
#define FT f32m2
#define UT u32m2
#define IT i32m2
#define BT b16
#define OP_(a,t) __riscv_##a##_##t
#define OP(a,t) OP_(a,t)
#define OP2_(a,t1,t2) __riscv_##a##_##t1##_##t2
#define OP2(a,t1,t2) OP2_(a,t1,t2)
#define FMU_(a,t) __riscv_##a##_##t##_mu
#define FMU2(a,t) FMU_(a,t)
#define FMU(a) FMU2(a,FT)
#define F(a) OP(a,FT)
#define U(a) OP(a,UT)
#define I(a) OP(a,IT)
#define IM(a) OP2(a,UT,BT)
#define FU __riscv_vreinterpret_v_f32m2_u32m2
#define UF __riscv_vreinterpret_v_u32m2_f32m2
#define UI __riscv_vreinterpret_v_u32m2_i32m2

__attribute__ ((noinline, noclone, riscv_vector_cc))
vfloat32m2_t _ZGV2Nxv_logf (vfloat32m2_t vx_arg)
{
  const struct veclibm_logf_data *p = &veclibm_logf_data;
  size_t vl = __riscv_vsetvlmax_e32m2 ();

  /* vfclass produces the 10-bit class word and raises nothing; upstream
     IDENTIFY(vclass, stencil, mask) is "(vclass & stencil) != 0"
     (rvvlm.h:252, rvvlm_logD.inc.h:10, :16, :19, :22, :28).  The 0x39F
     stencil is the 0x3BF set with the positive-denormal bit cleared, which is
     the narrowed set upstream uses for the 1.0 substitution and the special
     return (:22, :273); positive subnormals keep their own value.  */
  vuint32m2_t vcls = U (vfclass_v)(vx_arg, vl);
  vbool16_t m_special = IM (vmsgtu_vx)(U (vand_vx)(vcls, 0x39fu, vl), 0u, vl);
  vbool16_t m_neg_nan = IM (vmsgtu_vx)(U (vand_vx)(vcls, 0x307u, vl), 0u, vl);
  vbool16_t m_pos_inf = IM (vmsgtu_vx)(U (vand_vx)(vcls, 0x080u, vl), 0u, vl);
  vbool16_t m_zero = IM (vmsgtu_vx)(U (vand_vx)(vcls, 0x018u, vl), 0u, vl);
  vbool16_t m_neg_dom = IM (vmsgtu_vx)(U (vand_vx)(vcls, 0x107u, vl), 0u, vl);
  vbool16_t m_pos_sub = IM (vmsgtu_vx)(U (vand_vx)(vcls, 0x020u, vl), 0u, vl);

  /* Special lanes become 1.0f on the narrowed stencil (upstream :26), then
     positive subnormals are scaled by 2^64 with n_adjust = 64 (:28-31).  Both
     are masked and exact, so no lane raises a flag and no lane can overflow.  */
  vfloat32m2_t vx = F (vfmerge_vfm)(vx_arg, 1.0f, m_special, vl);
  vx = FMU (vfmul_vf)(m_pos_sub, vx, vx, 0x1p64f, vl);

  /* Argument reduction on the bit word, upstream :204-209.  The exponent
     shift is the unsigned wraparound form of the upstream signed one, and
     n_adjust is folded into the integer exponent before the conversion.  */
  vuint32m2_t ux = FU (vx);
  vuint32m2_t un = U (vsrl_vx)(U (vadd_vx)(U (vsrl_vx)(ux, 15, vl), 150u, vl),
                            8, vl);
  vuint32m2_t unb = U (vsub_vx)(un, 127u, vl);
  vuint32m2_t uxb = U (vsub_vv)(ux, U (vsll_vx)(unb, 23, vl), vl);
  vfloat32m2_t vxx = UF (uxb);
  vuint32m2_t uadj = U (vmerge_vxm)(U (vmv_v_x)(0u, vl), 64u, m_pos_sub, vl);
  vint32m2_t vn = UI (U (vsub_vv)(unb, uadj, vl));
  vfloat32m2_t vnf = F (vfcvt_f_x_v)(vn, vl);

  /* r = 2(X-1)/(X+1) with the second-order Newton residual, upstream
     :212-219 / DIV_N1D2.  X-1 is exact by Sterbenz, the doubling is exact,
     and delta_d is exactly (X+1) - fl(X+1) in binary32.  */
  vfloat32m2_t onef = F (vfmv_v_f)(1.0f, vl);
  vfloat32m2_t vnum = F (vfsub_vv)(vxx, onef, vl);
  vnum = F (vfadd_vv)(vnum, vnum, vl);
  vfloat32m2_t vden = F (vfadd_vv)(vxx, onef, vl);
  vfloat32m2_t vdd = F (vfrsub_vf)(vden, 1.0f, vl);
  vdd = F (vfadd_vv)(vdd, vxx, vl);
  vfloat32m2_t vq = F (vfdiv_vv)(vnum, vden, vl);
  vfloat32m2_t vdr = F (vfnmsac_vv)(vnum, vq, vden, vl);
  vdr = F (vfnmsac_vv)(vdr, vq, vdd, vl);
  vdr = F (vfmul_vv)(vdr, F (vfrec7_v)(vden, vl), vl);

  /* 2 atanh(r/2) series: P(s) = c0 + s(c1 + ... + s(c6)...), s = r^2,
     evaluated with the upstream PSTEP form (rvvlm.h:77) and then folded into
     r + r^3 P(s) (upstream :225-238).

     Per-cell Estrin switch (opt-06): the Horner chain below is six fused
     multiply-adds deep and sits on the serial head of the kernel.  Grouping it
     as (c0 + c1 s) + s^2 ((c2 + c3 s) + s^2 (c4 + c5 s + c6 s^2)) shortens the
     dependency chain to four steps at the price of one extra power vector
     (s^2) and a wider set of live values; it changes the association order, so
     individual binary32 lanes may move by one rounding step.  A cell that does
     not benefit from the shorter chain keeps the Horner form by defining
     VECLIBM_LOGF_ESTRIN 0 in its translation unit, which leaves the rest of
     this kernel untouched.  */
#ifndef VECLIBM_LOGF_ESTRIN
# define VECLIBM_LOGF_ESTRIN 1
#endif
  vfloat32m2_t vr2 = F (vfmul_vv)(vq, vq, vl);
  vfloat32m2_t vr3 = F (vfmul_vv)(vr2, vq, vl);
#if VECLIBM_LOGF_ESTRIN
  vfloat32m2_t vr4 = F (vfmul_vv)(vr2, vr2, vl);                        /* s^2 */
  vfloat32m2_t vpA = F (vfmadd_vv)(F (vfmv_v_f)(p->poly[1], vl), vr2,
                           F (vfmv_v_f)(p->poly[0], vl), vl);
  vfloat32m2_t vpB = F (vfmadd_vv)(F (vfmv_v_f)(p->poly[3], vl), vr2,
                           F (vfmv_v_f)(p->poly[2], vl), vl);
  vfloat32m2_t vpC = F (vfmadd_vv)(F (vfmv_v_f)(p->poly[5], vl), vr2,
                           F (vfmv_v_f)(p->poly[4], vl), vl);
  vpC = F (vfmadd_vv)(F (vfmv_v_f)(p->poly[6], vl), vr4, vpC, vl);
  vpB = F (vfmadd_vv)(vpC, vr4, vpB, vl);
  vfloat32m2_t vpoly = F (vfmadd_vv)(vpB, vr4, vpA, vl);
#else
  vfloat32m2_t vpoly = F (vfmv_v_f)(p->poly[6], vl);
  vpoly = F (vfmadd_vv)(vpoly, vr2, F (vfmv_v_f)(p->poly[5], vl), vl);
  vpoly = F (vfmadd_vv)(vpoly, vr2, F (vfmv_v_f)(p->poly[4], vl), vl);
  vpoly = F (vfmadd_vv)(vpoly, vr2, F (vfmv_v_f)(p->poly[3], vl), vl);
  vpoly = F (vfmadd_vv)(vpoly, vr2, F (vfmv_v_f)(p->poly[2], vl), vl);
  vpoly = F (vfmadd_vv)(vpoly, vr2, F (vfmv_v_f)(p->poly[1], vl), vl);
  vpoly = F (vfmadd_vv)(vpoly, vr2, F (vfmv_v_f)(p->poly[0], vl), vl);
#endif
  vfloat32m2_t vcorr = F (vfmadd_vv)(vpoly, vr3, vdr, vl);

  /* Reconstruction, upstream :244-271 with LOGB_2 = ln2 and LOGB_e = 1:
     n*ln2_hi is split by PROD_X1Y1 (rvvlm.h:157), A + r by FAST2SUM
     (rvvlm.h:115), the remaining terms are accumulated in the low part.  */
  vfloat32m2_t vhi = F (vfmv_v_f)(p->ln2_hi, vl);
  vfloat32m2_t vA = F (vfmul_vv)(vnf, vhi, vl);
  vfloat32m2_t va = F (vfmsub_vv)(vhi, vnf, vA, vl);
  vfloat32m2_t vS = F (vfadd_vv)(vA, vq, vl);
  vfloat32m2_t vs = F (vfsub_vv)(vA, vS, vl);
  vs = F (vfadd_vv)(vs, vq, vl);
  vs = F (vfadd_vv)(vs, va, vl);
  vs = F (vfadd_vv)(vs, vcorr, vl);
  vs = F (vfmacc_vf)(vs, p->ln2_lo, vnf, vl);
  vfloat32m2_t vy = F (vfadd_vv)(vS, vs, vl);

  /* Special-value returns are bit patterns merged over the numeric result in
     the upstream order (:16-25 builds the special argument first, :273 merges
     it last), which is exact and raises nothing.  */
  vuint32m2_t vyb = FU (vy);
  vyb = U (vmerge_vxm)(vyb, 0xff800000u, m_zero, vl);
  vyb = U (vmerge_vxm)(vyb, 0x7fc00000u, m_neg_nan, vl);
  vyb = U (vmerge_vxm)(vyb, 0x7f800000u, m_pos_inf, vl);

  /* log(+1) is exactly +0 in every rounding mode.  Under roundTowardNegative
     this kernel otherwise reaches that zero through exact sums of
     opposite-signed operands (num = X-1 at :117, the quotient and both
     Newton residuals at :122-125, and the final vS + vs at :147-153), which
     IEEE 754-2019 6.3 signs -0.  Upstream never meets the case because it
     runs the kernel under SET_ROUNDTONEAREST (rvvlm_logD.inc.h:186) and
     restores the caller's mode at :281; this migration keeps the caller's
     frm, so +0 is selected here from the original input word.  +1.0 is not
     in the 0x39F substitution stencil, so no special class is affected.  */
  vbool16_t m_one = IM (vmseq_vx)(FU (vx_arg), 0x3f800000u, vl);
  vyb = U (vmerge_vxm)(vyb, 0x00000000u, m_one, vl);

  /* DZ and NV are raised by masked probes over exactly the lanes that need
     them: 1/0 is exact on every other lane and 0/0 likewise, so neither
     probe disturbs the numeric path.  Results are discarded.  */
  vfloat32m2_t vdz_den = F (vfmerge_vfm)(onef, 0.0f, m_zero, vl);
  vfloat32m2_t vnv_arg = F (vfmerge_vfm)(onef, 0.0f, m_neg_dom, vl);
  vfloat32m2_t flag_dz = F (vfdiv_vv)(onef, vdz_den, vl);
  vfloat32m2_t flag_nv = F (vfdiv_vv)(vnv_arg, vnv_arg, vl);
  __asm__ volatile ("" : : "vr" (flag_dz));
  __asm__ volatile ("" : : "vr" (flag_nv));
  return UF (vyb);
}
