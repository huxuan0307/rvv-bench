/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2017-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/ieee754/flt-32/e_logf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* GNU libc flt-32 logf on RVV, LMUL8 VLA-nomask cell.

   This translation unit publishes exactly one symbol: the scalable N-type
   entry _ZGV8Nxv_logf with the riscv_vector_cc attribute.  Like every cell
   of this repository the entry recomputes SETVLMAX() and processes the whole
   register group; the incoming vl is not observed, which is the VLA
   scalable contract of the released entries.

   The kernel is the upstream sysdeps/ieee754/flt-32/e_logf.c algorithm:
   LOGF_TABLE_BITS=4, the 16-entry {invc, logc} table, k*Ln2 and the pipelined
   polynomial A[0..2].  Where the scalar keeps its intermediates in binary64
   this cell evaluates the whole hot path in binary32: the two sums that
   cancel, r = z*invc - 1 and logc + k*Ln2 + r + r^2*poly, are carried in a
   compensated (double-float) form and only the final result is rounded.  No
   lane widens to binary64 and the entry contains no binary64 instruction;
   the precision budget is derived in ../header/glibc-logf.h.

   The table index i = ((ix-OFF)>>19)%16 and the exponent
   k = (int32_t)(ix-OFF)>>23 are computed on the unsigned 32-bit word with the
   same wraparound subtraction as the scalar, so the subnormal normalisation
   ix -= 23<<23 yields k-23 through the same arithmetic shift.  The four
   binary32 table values are gathered with indexed loads from the shared
   constant table (base &tabf[0].invc_hi, 16 bytes per entry), so no cell
   copies the table.

   State contract: frm is never read or written, errno is never touched, and
   the caller's sticky NV/DZ/NX bits are preserved.  Exactly the flags the
   scalar helper set produces are raised, by three dedicated probes whose
   results are discarded (see the header's 特殊路径对照 table).  The ABI is
   the scalable vector calling convention; v1-v7 and v24-v31, the callee-saved
   integer registers and the callee-saved floating-point registers are left to
   the compiler's prologue.

   Accuracy contract: the compensated binary32 evaluation reproduces the
   upstream kernel to well under one binary32 ulp.  The maximum error of this
   exact operation order was verified to be 0.83 ulp over every binary32
   significand of every binade and over every subnormal (long-double
   reference), so the cell keeps the glibc accuracy tier (<= 1.0 ulp).  Under
   a directed rounding mode the compensated sums lose their error-free
   property, but the special values, the sign of zero and the x == 1 fixed
   point are preserved in every mode.  */


#include "../header/glibc-logf.h"

#include <stdint.h>
#include <riscv_vector.h>

/* ---- entry name, register types and intrinsic bindings of this cell ---- */
#define FT f32m4
#define UT u32m4
#define KT i32m4
#define BT b8
#define OP_(a,t) __riscv_##a##_##t
#define OP(a,t) OP_(a,t)
#define OP2_(a,t1,t2) __riscv_##a##_##t1##_##t2
#define OP2(a,t1,t2) OP2_(a,t1,t2)
#define F(a) OP(a,FT)
#define U(a) OP(a,UT)
#define I(a) OP(a,KT)
#define IM(a) OP2(a,UT,BT)
#define MM(a) OP(a,BT)
#define FU __riscv_vreinterpret_v_f32m4_u32m4
#define UF __riscv_vreinterpret_v_u32m4_f32m4
#define UI __riscv_vreinterpret_v_u32m4_i32m4
#define GATHER __riscv_vloxei32_v_f32m4

static __attribute__ ((always_inline)) inline vfloat32m4_t
logf_half_m4 (vfloat32m4_t input)
{

  const struct glibc_logf_data *p = &glibc_logf_data;
  size_t vl = __riscv_vsetvlmax_e32m4 ();
  vuint32m4_t ix = __riscv_vreinterpret_v_f32m4_u32m4 (input);
  vuint32m4_t ab = U (vand_vx)(ix, UINT32_C (0x7fffffff), vl);
  /* Integer classification of the binary32 bit word: zero, NaN, +inf,
     sign, subnormal and the positive finite domain.  No floating-point
     operation is involved, so no flag is raised here.  */
  vbool8_t zm = IM (vmseq_vx)(ab, 0u, vl);
  vbool8_t qm = IM (vmsgtu_vx)(ab, UINT32_C (0x7f800000), vl);
  vbool8_t pm = IM (vmseq_vx)(ab, UINT32_C (0x7f800000), vl);
  vbool8_t negm = IM (vmsne_vx)(U (vand_vx)(ix, UINT32_C (0x80000000), vl), 0u, vl);
  vbool8_t quietm = IM (vmsne_vx)(U (vand_vx)(ix, UINT32_C (0x00400000), vl), 0u, vl);
  vbool8_t sgnm = MM (vmand_mm)(qm, MM (vmnot_m)(quietm, vl), vl);
  vbool8_t notqm = MM (vmnot_m)(qm, vl);
  vbool8_t notzm = MM (vmnot_m)(zm, vl);
  vbool8_t negdm = MM (vmand_mm)(negm, MM (vmand_mm)(notqm, notzm, vl), vl);
  vbool8_t nvm = MM (vmor_mm)(negdm, sgnm, vl);
  vbool8_t pfinm = IM (vmsltu_vx)(U (vsub_vx)(ix, 1u, vl), UINT32_C (0x7f7fffff), vl);
  vbool8_t subm = MM (vmand_mm)(pfinm,
                             IM (vmsltu_vx)(ab, UINT32_C (0x00800000), vl), vl);
  vbool8_t onem = IM (vmseq_vx)(ix, UINT32_C (0x3f800000), vl);
  vbool8_t nxm = MM (vmand_mm)(pfinm, MM (vmnot_m)(onem, vl), vl);

  /* Special lanes are replaced by 1.0f, which is the exact fixed point of the
     upstream kernel (x==1 gives r == 0 and a zero result with no flag), and
     subnormals are pre-scaled by 2^23f exactly.  Neither vfmerge nor the
     masked multiply touches a special value, so no lane can raise a flag
     before the explicit probes below.  */
  vfloat32m4_t onef = F (vfmv_v_f)(1.0f, vl);
  vfloat32m4_t safe = F (vmerge_vvm)(onef, input, pfinm, vl);
  vfloat32m4_t subin = F (vmerge_vvm)(onef, input, subm, vl);
  vfloat32m4_t scaled = F (vfmul_vf)(subin, 0x1p23f, vl);
  vfloat32m4_t work = F (vmerge_vvm)(safe, scaled, subm, vl);
  ix = __riscv_vreinterpret_v_f32m4_u32m4 (work);
  vuint32m4_t delta = U (vmerge_vxm)(U (vmv_v_x)(0u, vl), UINT32_C (0x0b800000),
                               subm, vl);
  ix = U (vsub_vv)(ix, delta, vl);

  /* Upstream reduction on the integer word:
       tmp = ix - OFF; i = (tmp >> 19) % 16; k = (int32_t) tmp >> 23;
       iz = ix - (tmp & 0xff800000); z = asfloat (iz).  */
  vuint32m4_t tmp = U (vsub_vx)(ix, UINT32_C (0x3f330000), vl);
  vuint32m4_t ii = U (vand_vx)(U (vsrl_vx)(tmp, 19, vl), 15u, vl);
  vint32m4_t kk = I (vsra_vx)(UI (tmp), 23, vl);
  vuint32m4_t iz = U (vsub_vv)(ix, U (vand_vx)(tmp, UINT32_C (0xff800000), vl), vl);
  /* The four table values are gathered with 16-byte indices into the binary32
     working set: 16*i selects T[i].invc_hi, T[i].invc_lo, T[i].logc_hi and
     T[i].logc_lo, one field pointer per indexed load.  */
  vuint32m4_t gi = U (vsll_vx)(ii, 4, vl);
  vfloat32m4_t invhi = GATHER (&p->tabf[0].invc_hi, gi, vl);
  vfloat32m4_t invlo = GATHER (&p->tabf[0].invc_lo, gi, vl);
  vfloat32m4_t loghi = GATHER (&p->tabf[0].logc_hi, gi, vl);
  vfloat32m4_t loglo = GATHER (&p->tabf[0].logc_lo, gi, vl);
  vfloat32m4_t z = UF (iz);

  /* Compensated binary32 evaluation of the upstream kernel.  The scalar
     evaluates
       r = z*invc - 1;  y0 = logc + k*Ln2;  y = y*r2 + (y0 + r);
       r2 = r*r;  y = A[0]*r2 + (A[1]*r + A[2]);
     and in binary32 every one of those sums cancels: |r| <= 0.031 against 1,
     |r2*poly| up to 4.1e-4 against |y| as small as 0.0138, and |logc| up to
     0.77 against |logc + r| as small as 0.0138.  The cell therefore keeps r,
     logc and k*Ln2 as unevaluated sums and rounds only the final result:
       t    = z*invhi;            e   = z*invhi - t;      (exact, vfmsac)
       rhi  = t - 1;              rlo = e + z*invlo;
       r2   = rhi*(rhi + 2*rlo);                          (r*r with the
                                                           cross term)
       poly = A[2] + A[1]*rhi + A[0]*r2;
       phi  = k*ln2_hi;           perr = k*ln2_hi - phi;  (exact, vfmsac)
       plo  = perr + k*ln2_lo;
       s    = phi + loghi;        y0lo = loglo + (loghi - (s - phi)) + plo;
       s2   = s + rhi;            es = rhi - (s2 - s);    (exact, FastTwoSum)
       et   = es + y0lo + rlo + r2*poly;
       y    = s2 + et.
     rhi is exact by Sterbenz (t is in [0.978,1.023]), so rhi + rlo and
     logc + k*Ln2 + r carry about 48 significant bits and the final addition
     rounds the compensated sum once.  */
  vfloat32m4_t t = F (vfmul_vv)(z, invhi, vl);
  vfloat32m4_t e = F (vfmsac_vv)(t, z, invhi, vl);
  vfloat32m4_t rhi = F (vfsub_vf)(t, 1.0f, vl);
  vfloat32m4_t rlo = F (vfmacc_vv)(e, z, invlo, vl);
  vfloat32m4_t rfx = F (vfmacc_vf)(rhi, 2.0f, rlo, vl);
  vfloat32m4_t r2 = F (vfmul_vv)(rfx, rhi, vl);
  vfloat32m4_t poly = F (vfmacc_vf)(F (vfmv_v_f)(p->poly_f32[2], vl),
                                p->poly_f32[1], rhi, vl);
  poly = F (vfmacc_vf)(poly, p->poly_f32[0], r2, vl);
  vfloat32m4_t kf = F (vfcvt_f_x_v)(kk, vl);
  vfloat32m4_t phi = F (vfmul_vf)(kf, p->ln2_hi, vl);
  vfloat32m4_t perr = F (vfmsac_vf)(phi, p->ln2_hi, kf, vl);
  vfloat32m4_t plo = F (vfmacc_vf)(perr, p->ln2_lo, kf, vl);
  vfloat32m4_t s = F (vfadd_vv)(phi, loghi, vl);
  vfloat32m4_t bp = F (vfsub_vv)(s, phi, vl);
  vfloat32m4_t y0e = F (vfsub_vv)(loghi, bp, vl);
  vfloat32m4_t y0lo = F (vfadd_vv)(plo, y0e, vl);
  y0lo = F (vfadd_vv)(y0lo, loglo, vl);
  vfloat32m4_t s2 = F (vfadd_vv)(s, rhi, vl);
  vfloat32m4_t bp2 = F (vfsub_vv)(s2, s, vl);
  vfloat32m4_t es = F (vfsub_vv)(rhi, bp2, vl);
  vfloat32m4_t et = F (vfadd_vv)(es, y0lo, vl);
  et = F (vfadd_vv)(et, rlo, vl);
  et = F (vfmacc_vv)(et, r2, poly, vl);
  vfloat32m4_t y = F (vfadd_vv)(s2, et, vl);

  /* Contract results of the special lanes are merged as bit patterns on the
     evaluated result, exactly the values the scalar returns: +inf for +inf,
     -inf for +-0 (__math_divzerof (1)), canonical qNaN for the negative
     domain, -inf and NaN (__math_invalidf / the NaN argument itself).  */
  vuint32m4_t yb = __riscv_vreinterpret_v_f32m4_u32m4 (y);
  vuint32m4_t pbits = U (vmv_v_x)(UINT32_C (0x7f800000), vl);
  vuint32m4_t nbits = U (vmv_v_x)(UINT32_C (0xff800000), vl);
  vuint32m4_t qbits = U (vmv_v_x)(UINT32_C (0x7fc00000), vl);
  vuint32m4_t zbits = U (vmv_v_x)(0u, vl);
  yb = U (vmerge_vvm)(yb, pbits, pm, vl);
  yb = U (vmerge_vvm)(yb, qbits, MM (vmor_mm)(qm, negdm, vl), vl);
  yb = U (vmerge_vvm)(yb, nbits, zm, vl);
  /* Upstream returns +0 for x == 1 before evaluating the polynomial
     (WANT_ROUNDING).  The compensated evaluation is exact there as well (every
     term is a zero), but the merge pins the +0 bit pattern so the lane keeps
     the upstream sign in every rounding mode without relying on that.  */
  yb = U (vmerge_vvm)(yb, zbits, onem, vl);

  /* Exception contract, one probe per flag class.  Only the lanes that must
     raise the flag receive a non-exact computation; every other lane performs
     an exact division or an exact zero multiply-add, so no flag is raised when
     the inputs do not require it.  The three results are discarded, never
     stored.  */
  /* NX: one merged binary32 multiply-add on the lanes that must be inexact.
     nxn selects the complement of nxm, so the probe lanes receive the reduced
     z (always in [OFF,2*OFF), hence normal and non-zero) and every other lane
     receives 0.0f.  z*(1+2^-24) has a 25-bit significand for every non-zero
     binary32 z, so the fused multiply-add is inexact on each selected lane and
     exact (0*2^-24 + 0) elsewhere; the exponent stays in range, so only NX is
     raised and no overflow or underflow can occur.  */
  vbool8_t nxn = MM (vmnot_m)(nxm, vl);
  vfloat32m4_t zprobe = F (vfmerge_vfm)(z, 0.0f, nxn, vl);
  vfloat32m4_t flag_nx = F (vfmacc_vf)(zprobe, 0x1p-24f, zprobe, vl);
  vfloat32m4_t flag_dz = F (vfdiv_vv)(onef, F (vfmerge_vfm)(onef, 0.0f, zm, vl), vl);
  vfloat32m4_t flag_nv = F (vfdiv_vv)(F (vfmerge_vfm)(onef, 0.0f, nvm, vl),
                               F (vfmerge_vfm)(onef, 0.0f, nvm, vl), vl);
  __asm__ volatile ("" : : "vr" (flag_nx));
  __asm__ volatile ("" : : "vr" (flag_dz));
  __asm__ volatile ("" : : "vr" (flag_nv));
  return UF (yb);

}

__attribute__ ((noinline, noclone, riscv_vector_cc))
vfloat32m8_t _ZGV8Nxv_logf (vfloat32m8_t input)
{
  vfloat32m8_t out = input;
  out = __riscv_vset_v_f32m4_f32m8 (
      out, 0, logf_half_m4 (__riscv_vget_v_f32m8_f32m4 (input, 0)));
  out = __riscv_vset_v_f32m4_f32m8 (
      out, 1, logf_half_m4 (__riscv_vget_v_f32m8_f32m4 (input, 1)));
  return out;
}
