/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2018-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/ieee754/flt-32/s_cosf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* GNU libc flt-32 cosf on RVV, LMUL4 VLA-nomask cell: the RVV widening
   kernel described in ../header/glibc.h.

   The f32 register group is LMUL4, so the double work vector is f64 LMUL8,
   which RVV does provide; the parameterized core is instantiated unchanged,
   exactly like the f64 cos LMUL4 unit.  This translation unit defines the
   scalable N-type entry _ZGV4Nxv_cosf only, which is what keeps each of the
   four cosf cells down to a single public symbol: there is no array shell and
   no fixed-lane shell here, so no cell can resolve another cell's symbol.

   The cell keeps the pre-change kernel on purpose.  Measured on this archive,
   the Estrin polynomial grouping cost 23.3% and the hot/cold function split
   5.5% of the throughput of this cell, while the FMA spelling that puts the
   product in vd (vfmadd) with a whole-group copy of the live powers is what
   the LMUL8 register pressure of the f64 work type tolerates best.  The
   LMUL1/LMUL2 cells, whose double work type is narrower, ship the optimised
   form instead. */

#include "../header/glibc.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <riscv_vector.h>

/* ---- entry names and register types of this cell ---- */
#define CORE cosfvec_core_m4
#define SETVLMAX __riscv_vsetvlmax_e32m4
#define SCALAR cosf
#define FV vfloat32m4_t
#define UV vuint32m4_t
#define DV vfloat64m8_t
#define IV vint64m8_t
#define BV vbool8_t
#define FT f32m4
#define UT u32m4
#define DT f64m8
#define IT i64m8
#define BT b8
#define FU __riscv_vreinterpret_v_f32m4_u32m4
#define UGE __riscv_vmsgeu_vx_u32m4_b8
#define ULT __riscv_vmsltu_vx_u32m4_b8
#define WIDEN __riscv_vfwcvt_f_f_v_f64m8
#define NARROW __riscv_vfncvt_f_f_w_f32m4
#define RTZI __riscv_vfcvt_rtz_x_f_v_i64m8
#define I2F __riscv_vfcvt_f_x_v_f64m8

/* ---- intrinsic spelling helpers: OP/OP2 paste the SEW/LMUL type suffix of
   this cell onto an RVV intrinsic stem, F/D/U/I/IM/MM bind the stems to the
   cell's float, double, unsigned, signed and mask types. ---- */
#define OP_(a,t) __riscv_##a##_##t
#define OP(a,t) OP_(a,t)
#define OP2_(a,t1,t2) __riscv_##a##_##t1##_##t2
#define OP2(a,t1,t2) OP2_(a,t1,t2)
#define F(a) OP(a,FT)
#define D(a) OP(a,DT)
#define U(a) OP(a,UT)
#define I(a) OP(a,IT)
#define IM(a) OP2(a,IT,BT)   /* i64 compare -> mask */
#define MM(a) OP(a,BT)       /* mask-only reductions */
#define COSF_CAT_(a,b) a##b
#define COSF_CAT(a,b) COSF_CAT_(a,b)

/* Register core of the cell: pure vector body, called only after the caller
   has established that no lane needs the scalar path. */
static __attribute__((always_inline)) inline FV COSF_CAT(CORE,_calc)(FV a, size_t vl)
{
  const struct glibc_cosf_data *p = &glibc_cosf_data;
  UV ub = FU(a);
  UV ab = U(vand_vx)(ub, UINT32_C(0x7fffffff), vl);
  /* glibc abstop12 comparisons, expressed on the whole |bits| word.  */
  BV tiny = ULT(ab, UINT32_C(0x39800000), vl);   /* |y| < 2^-12 */
  /* The scalar leaves this branch through an early return; zero those lanes
     so the inactive polynomial work cannot raise a spurious inexact flag. */
  FV calc = F(vfmerge_vfm)(a, 0.0f, tiny, vl);
  DV x = WIDEN(calc, vl);
  DV xt = D(vfmul_vf)(x, p->hpi_inv, vl);
  IV ni = RTZI(xt, vl);                          /* (int32_t)r : truncation */
  ni = I(vadd_vx)(ni, INT64_C(0x800000), vl);
  ni = I(vsra_vx)(ni, 24, vl);
  DV nd = I2F(ni, vl);
  /* x - (double)n * pi/2, fused exactly like the scalar's contracted form. */
  DV xr = D(vfnmsac_vf)(x, p->hpi, nd, vl);
  /* sign[n & 3] is -1 exactly when ((n + 1) & 2) != 0. */
  DV nxr = D(vfneg_v)(xr, vl);
  BV neg = IM(vmsne_vx)(I(vand_vx)(I(vadd_vx)(ni, 1, vl), 2, vl), 0, vl);
  DV xs = D(vmerge_vvm)(xr, nxr, neg, vl);
  /* Polynomial phase, Horner form.  vfmadd puts the product in vd, so the
     powers have to stay live; that is the pre-change spelling of the same
     algebra, (xr + x3*s1) + x5*s1p for the sine and
     ((c0 + c1*x2) + c2*x4) + c2p*x6 for the cosine. */
  DV x2 = D(vfmul_vv)(xr, xr, vl);
  DV x3 = D(vfmul_vv)(xs, x2, vl);
  DV x5 = D(vfmul_vv)(x3, x2, vl);
  DV s1p = D(vfmadd_vf)(x2, p->s3, D(vfmv_v_f)(p->s2, vl), vl);
  DV sinv = D(vfmadd_vv)(x5, s1p,
                         D(vfmadd_vf)(x3, p->s1, xs, vl), vl);
  DV x4 = D(vfmul_vv)(x2, x2, vl);
  DV x6 = D(vfmul_vv)(x4, x2, vl);
  DV c2p = D(vfmadd_vf)(x2, p->c4, D(vfmv_v_f)(p->c3, vl), vl);
  DV c1p = D(vfmadd_vf)(x2, p->c1, D(vfmv_v_f)(p->c0, vl), vl);
  DV cosv = D(vfmadd_vv)(x6, c2p, D(vfmadd_vf)(x4, p->c2, c1p, vl), vl);
  /* table[1] (n & 2) negates the cosine polynomial. */
  DV ncosv = D(vfneg_v)(cosv, vl);
  BV q = IM(vmsne_vx)(I(vand_vx)(ni, 2, vl), 0, vl);
  cosv = D(vmerge_vvm)(cosv, ncosv, q, vl);
  /* sinf_poly() evaluates the sine polynomial for even n, the cosine for
     n ^ 1; cosf only ever returns the n ^ 1 selection. */
  BV cosp = IM(vmseq_vx)(I(vand_vx)(ni, 1, vl), 0, vl);
  FV out = NARROW(D(vmerge_vvm)(sinv, cosv, cosp, vl), vl);
  /* cosf early-returns 1 for tiny y, without touching the underflow flags. */
  out = F(vfmerge_vfm)(out, 1.0f, tiny, vl);
  return out;
}

/* Vector body: the cold test and the scalar fallback are inlined here, which
   is the pre-change form of the cell.  The scalar fallback is the only
   non-leaf part and only a register that actually holds a |y| >= 120 lane
   pays for it. */
static __attribute__((always_inline)) inline FV COSF_CAT(CORE,_body)(FV a, size_t vl)
{
  UV ub = FU(a);
  UV ab = U(vand_vx)(ub, UINT32_C(0x7fffffff), vl);
  BV cold = UGE(ab, UINT32_C(0x42f00000), vl);
  size_t nc = MM(vcpop_m)(cold, vl);
  FV safe = a;
  if (__builtin_expect(nc != 0, 0))
    safe = F(vfmerge_vfm)(safe, 0.0f, cold, vl);
  FV out = COSF_CAT(CORE,_calc)(safe, vl);
  if (__builtin_expect(nc != 0, 0))
    {
      float original[vl], values[vl];
      F(vse32_v)(original, a, vl);
      F(vse32_v)(values, out, vl);
      for (size_t i = 0; i < vl; ++i)
        {
          uint32_t b;
          __builtin_memcpy(&b, &original[i], 4);
          if ((b & UINT32_C(0x7fffffff)) >= UINT32_C(0x42f00000))
            values[i] = SCALAR(original[i]);
        }
      out = F(vle32_v)(values, vl);
    }
  return out;
}

/* The entries compute the RNE result whatever frm the caller selected and
   restore the caller's frm, which is the released GLIBC_2.45 contract the ABI
   suite checks (all five legal frm values must give the same bits).  Only the
   frm CSR is written when the caller selected something other than RNE: a CSR
   access costs tens of cycles on the target and callers normally leave RNE
   selected, so the fast path pays one frrm and no CSR write. */
static __attribute__((always_inline)) inline unsigned COSF_CAT(CORE,_frm_rne)(void)
{
  /* The "+r" constraint and the memory clobber keep the read where it is: a
     plain "=r" output lets the scheduler move the frrm across the compute. */
  unsigned long frm = 0;
  __asm__ volatile ("frrm %0" : "+r" (frm) : : "memory");
  if (frm != 0ul)
    __asm__ volatile ("fsrm %0" : : "r" (0ul) : "memory");
  return (unsigned) frm;
}

static __attribute__((always_inline)) inline void COSF_CAT(CORE,_frm_restore)(unsigned v)
{
  if (v == 0u)
    return;
  __asm__ volatile ("fsrm %0" : : "r" (v) : "memory");
}

static __attribute__((always_inline)) inline FV CORE(FV a, size_t vl)
{
  unsigned frm = COSF_CAT(CORE,_frm_rne)();
  FV out = COSF_CAT(CORE,_body)(a, vl);
  COSF_CAT(CORE,_frm_restore)(frm);
  return out;
}

/* Scalable N-type entry (vector PCS): processes the complete VLMAX of the
   register group, which is 16 lanes at VLEN=128 and scalable for any other
   VLEN. */
__attribute__((noinline,noclone,riscv_vector_cc))
FV _ZGV4Nxv_cosf (FV input)
{
  return CORE (input, SETVLMAX ());
}
