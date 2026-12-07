/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2017-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/ieee754/flt-32/e_logf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* GNU libc flt-32 logf on RVV, LMUL1 VLA-nomask cell.

   This translation unit publishes exactly one symbol: the scalable N-type
   entry _ZGV1Nxv_logf with the riscv_vector_cc attribute.  Like every cell
   of this repository the entry recomputes SETVLMAX() and processes the whole
   register group; the incoming vl is not observed, which is the VLA
   scalable contract of the released entries.

   The kernel is the upstream sysdeps/ieee754/flt-32/e_logf.c algorithm,
   widened to binary64 exactly where the scalar is binary64:
   LOGF_TABLE_BITS=4, the 16-entry {invc, logc} table, k*Ln2 and the pipelined
   polynomial A[0..2].  The table index i = ((ix-OFF)>>19)%16 and the exponent
   k = (int32_t)(ix-OFF)>>23 are computed on the unsigned 32-bit word with the
   same wraparound subtraction as the scalar, so the subnormal normalisation
   ix -= 23<<23 yields k-23 through the same arithmetic shift.  The four
   binary64 table values are gathered with a unit-stride indexed load from the
   shared constant table (base &tab[0].invc, index 2*i and 2*i+1), so no cell
   copies the table.

   State contract: frm is never read or written, errno is never touched, and
   the caller's sticky NV/DZ/NX bits are preserved.  Exactly the flags the
   scalar helper set produces are raised, by three dedicated probes whose
   results are discarded (see the header's 特殊路径对照 table).  The ABI is
   the scalable vector calling convention; v1-v7 and v24-v31, the callee-saved
   integer registers and the callee-saved floating-point registers are left to
   the compiler's prologue.

   Accuracy contract: the binary64 evaluation follows the frozen scalar
   object's contracted rounding (five fused multiply-adds plus one separate
   addition; see data/run/s03-migrate/glibc/raw/fma-basis.txt), so every lane
   is bit-identical to the scalar __logf result (published ULP error 0.818)
   before rounding mode effects; the self-check in
   data/run/s03-migrate/glibc/raw records the measured MPFR512 ULP.  */


#include "../header/glibc-logf.h"

#include <stdint.h>
#include <riscv_vector.h>

/* ---- entry name, register types and intrinsic bindings of this cell ---- */
#define FT f32m1
#define UT u32m1
#define DT f64m2
#define KT i32m1
#define DUT u64m2
#define BT b32
#define OP_(a,t) __riscv_##a##_##t
#define OP(a,t) OP_(a,t)
#define OP2_(a,t1,t2) __riscv_##a##_##t1##_##t2
#define OP2(a,t1,t2) OP2_(a,t1,t2)
#define F(a) OP(a,FT)
#define D(a) OP(a,DT)
#define U(a) OP(a,UT)
#define I(a) OP(a,KT)
#define U8(a) OP(a,DUT)
#define IM(a) OP2(a,UT,BT)
#define MM(a) OP(a,BT)
#define FU __riscv_vreinterpret_v_f32m1_u32m1
#define UF __riscv_vreinterpret_v_u32m1_f32m1
#define UI __riscv_vreinterpret_v_u32m1_i32m1
#define U2D __riscv_vwcvtu_x_x_v_u64m2
#define I2D __riscv_vfwcvt_f_x_v_f64m2
#define WIDEN __riscv_vfwcvt_f_f_v_f64m2
#define NARROW __riscv_vfncvt_f_f_w_f32m1
#define GATHER __riscv_vloxei64_v_f64m2

__attribute__ ((noinline, noclone, riscv_vector_cc))
vfloat32m1_t _ZGV1Nxv_logf (vfloat32m1_t input)
{
  const struct glibc_logf_data *p = &glibc_logf_data;
  size_t vl = __riscv_vsetvlmax_e32m1 ();
  vuint32m1_t ix = __riscv_vreinterpret_v_f32m1_u32m1 (input);
  vuint32m1_t ab = U (vand_vx)(ix, UINT32_C (0x7fffffff), vl);
  /* Integer classification of the binary32 bit word: zero, NaN, +inf,
     sign, subnormal and the positive finite domain.  No floating-point
     operation is involved, so no flag is raised here.  */
  vbool32_t zm = IM (vmseq_vx)(ab, 0u, vl);
  vbool32_t qm = IM (vmsgtu_vx)(ab, UINT32_C (0x7f800000), vl);
  vbool32_t pm = IM (vmseq_vx)(ab, UINT32_C (0x7f800000), vl);
  vbool32_t negm = IM (vmsne_vx)(U (vand_vx)(ix, UINT32_C (0x80000000), vl), 0u, vl);
  vbool32_t quietm = IM (vmsne_vx)(U (vand_vx)(ix, UINT32_C (0x00400000), vl), 0u, vl);
  vbool32_t sgnm = MM (vmand_mm)(qm, MM (vmnot_m)(quietm, vl), vl);
  vbool32_t notqm = MM (vmnot_m)(qm, vl);
  vbool32_t notzm = MM (vmnot_m)(zm, vl);
  vbool32_t negdm = MM (vmand_mm)(negm, MM (vmand_mm)(notqm, notzm, vl), vl);
  vbool32_t nvm = MM (vmor_mm)(negdm, sgnm, vl);
  vbool32_t pfinm = IM (vmsltu_vx)(U (vsub_vx)(ix, 1u, vl), UINT32_C (0x7f7fffff), vl);
  vbool32_t subm = MM (vmand_mm)(pfinm,
                             IM (vmsltu_vx)(ab, UINT32_C (0x00800000), vl), vl);
  vbool32_t onem = IM (vmseq_vx)(ix, UINT32_C (0x3f800000), vl);
  vbool32_t nxm = MM (vmand_mm)(pfinm, MM (vmnot_m)(onem, vl), vl);

  /* Special lanes are replaced by 1.0f, which is the exact fixed point of the
     upstream kernel (x==1 gives r == 0 and a zero result with no flag), and
     subnormals are pre-scaled by 2^23f exactly.  Neither vfmerge nor the
     masked multiply touches a special value, so no lane can raise a flag
     before the explicit probes below.  */
  vfloat32m1_t onef = F (vfmv_v_f)(1.0f, vl);
  vfloat32m1_t safe = F (vmerge_vvm)(onef, input, pfinm, vl);
  vfloat32m1_t subin = F (vmerge_vvm)(onef, input, subm, vl);
  vfloat32m1_t scaled = F (vfmul_vf)(subin, 0x1p23f, vl);
  vfloat32m1_t work = F (vmerge_vvm)(safe, scaled, subm, vl);
  ix = __riscv_vreinterpret_v_f32m1_u32m1 (work);
  vuint32m1_t delta = U (vmerge_vxm)(U (vmv_v_x)(0u, vl), UINT32_C (0x0b800000),
                               subm, vl);
  ix = U (vsub_vv)(ix, delta, vl);

  /* Upstream reduction on the integer word:
       tmp = ix - OFF; i = (tmp >> 19) % 16; k = (int32_t) tmp >> 23;
       iz = ix - (tmp & 0xff800000); z = asfloat (iz).  */
  vuint32m1_t tmp = U (vsub_vx)(ix, UINT32_C (0x3f330000), vl);
  vuint32m1_t ii = U (vand_vx)(U (vsrl_vx)(tmp, 19, vl), 15u, vl);
  vint32m1_t kk = I (vsra_vx)(UI (tmp), 23, vl);
  vuint32m1_t iz = U (vsub_vv)(ix, U (vand_vx)(tmp, UINT32_C (0xff800000), vl), vl);
  /* vloxei64 indices are byte offsets from the base pointer: 16 bytes per
     table entry.  Each gather passes its own field pointer as the base, so the
     same 16*i offset selects T[i].invc and T[i].logc respectively.  */
  vuint64m2_t gi = U2D (ii, vl);
  gi = U8 (vsll_vx)(gi, 4, vl);
  vfloat64m2_t invc = GATHER (&p->tab[0].invc, gi, vl);
  vfloat64m2_t logc = GATHER (&p->tab[0].logc, gi, vl);
  vfloat64m2_t zd = WIDEN (UF (iz), vl);
  vfloat64m2_t kd = I2D (kk, vl);

  /* Upstream binary64 evaluation with the rounding of the frozen scalar
     object.  The frozen toolchain compiles e_logf.c:78-86 with the C default
     -ffp-contract=fast, so the five multiply-adds are single fused operations
     in the scalar e_logf.o (fmadd.d at 0x58/0x6e/0x72/0x7e/0x82; evidence in
     data/run/s03-migrate/glibc/raw/fma-basis.txt).  The cell reproduces that
     contracted rounding with vfmacc, so every lane is bit-identical to the
     scalar __logf result:
       r = fma(z, invc, -1); y0 = fma(k, Ln2, logc); r2 = r*r;
       y = fma(A[1], r, A[2]); y = fma(A[0], r2, y);
       y = fma(y, r2, y0 + r); return (float) y.  y0 + r is the only separate
     rounded addition, exactly as in the scalar object.  */
  vfloat64m2_t r = D (vfmacc_vv)(D (vfmv_v_f)(-1.0, vl), zd, invc, vl);
  vfloat64m2_t y0 = D (vfmacc_vv)(logc, kd, D (vfmv_v_f)(p->ln2, vl), vl);
  vfloat64m2_t r2 = D (vfmul_vv)(r, r, vl);
  vfloat64m2_t y = D (vfmacc_vv)(D (vfmv_v_f)(p->poly[2], vl),
                          D (vfmv_v_f)(p->poly[1], vl), r, vl);
  y = D (vfmacc_vv)(y, D (vfmv_v_f)(p->poly[0], vl), r2, vl);
  vfloat64m2_t ys = D (vfmacc_vv)(D (vfadd_vv)(y0, r, vl), y, r2, vl);
  vfloat32m1_t narrowed = NARROW (ys, vl);

  /* Contract results of the special lanes are merged as bit patterns after
     the narrowing, exactly the values the scalar returns: +inf for +inf,
     -inf for +-0 (__math_divzerof (1)), canonical qNaN for the negative
     domain, -inf and NaN (__math_invalidf / the NaN argument itself).  */
  vuint32m1_t yb = __riscv_vreinterpret_v_f32m1_u32m1 (narrowed);
  vuint32m1_t pbits = U (vmv_v_x)(UINT32_C (0x7f800000), vl);
  vuint32m1_t nbits = U (vmv_v_x)(UINT32_C (0xff800000), vl);
  vuint32m1_t qbits = U (vmv_v_x)(UINT32_C (0x7fc00000), vl);
  vuint32m1_t zbits = U (vmv_v_x)(0u, vl);
  yb = U (vmerge_vvm)(yb, pbits, pm, vl);
  yb = U (vmerge_vvm)(yb, qbits, MM (vmor_mm)(qm, negdm, vl), vl);
  yb = U (vmerge_vvm)(yb, nbits, zm, vl);
  /* Upstream returns +0 for x == 1 before evaluating the polynomial
     (WANT_ROUNDING).  The binary64 kernel is exact there, but the final
     y*r2 + (y0 + r) is a sum of opposite-signed zeros, which rounds to -0
     under RDN; merge the +0 bit pattern so the lane keeps the upstream sign
     in every rounding mode.  */
  yb = U (vmerge_vvm)(yb, zbits, onem, vl);

  /* Exception contract, one probe per flag class.  Only the lanes that must
     raise the flag are given a non-exact operand; every other lane executes
     an exact 1/1 or 0*(1+2^-52), so the probe set is empty when the inputs do
     not require it.  The three results are discarded, never stored.  */
  /* NX: two exact-range binary64 multiplies on the lanes that must be
     inexact.  nxm is the positive finite domain except x == 1, so the
     non-selected lanes compute 1.0*(1.0) twice and stay exact.  For a
     power-of-two input the first multiply x*(1+2^-52) is exact in binary64 and
     the second (1+2^-52)^2 needs bits 0..-104, so it is always inexact; for
     any other input the odd binary32 significand makes the first multiply
     inexact.  binary64 has enough range that no f32 input can overflow or
     underflow these products, so only NX is raised.  */
  vfloat64m2_t nxin_d = WIDEN (F (vmerge_vvm)(onef, input, nxm, vl), vl);
  vfloat64m2_t nxm1_d = D (vmerge_vvm)(D (vfmv_v_f)(1.0, vl),
                                 D (vfmv_v_f)(0x1.0000000000001p+0, vl), nxm, vl);
  vfloat64m2_t nxm2_d = D (vmerge_vvm)(D (vfmv_v_f)(1.0, vl),
                                 D (vfmv_v_f)(0x1.0000000000001p+0, vl), nxm, vl);
  vfloat64m2_t nxp_d = D (vfmul_vv)(nxin_d, nxm1_d, vl);
  vfloat64m2_t flag_nx = D (vfmul_vv)(nxp_d, nxm2_d, vl);
  vfloat32m1_t flag_dz = F (vfdiv_vv)(onef, F (vfmerge_vfm)(onef, 0.0f, zm, vl), vl);
  vfloat32m1_t flag_nv = F (vfdiv_vv)(F (vfmerge_vfm)(onef, 0.0f, nvm, vl),
                               F (vfmerge_vfm)(onef, 0.0f, nvm, vl), vl);
  __asm__ volatile ("" : : "vr" (flag_nx));
  __asm__ volatile ("" : : "vr" (flag_dz));
  __asm__ volatile ("" : : "vr" (flag_nv));
  return UF (yb);
}
