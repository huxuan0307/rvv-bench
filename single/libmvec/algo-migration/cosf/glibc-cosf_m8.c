/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2018-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/ieee754/flt-32/s_cosf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* GNU libc flt-32 cosf on RVV, LMUL8 VLA-nomask cell: the RVV widening
   kernel described in ../header/glibc.h.

   The kernel computes in double, and RVV stops at LMUL8, so there is no f64
   LMUL16 work type for an f32 LMUL8 register group.  This cell therefore
   splits the LMUL8 input into its two f32 LMUL4 halves, runs the LMUL4 half
   core (f64 LMUL8 work vectors) on each half with that half's full VLMAX, and
   writes the two halves back.  The operation is element-wise, so the split is
   bit-identical to a single LMUL8 pass: same parameters, same order of
   operations per lane, same per-lane scalar fallback.  What the split costs
   is one wider load/store pair per call and one extra frm pair for the whole
   call; register pressure stays at the LMUL4 level, which is the only
   implementable choice because the alternative -- carrying the reduction in
   f32 integer arithmetic -- would change the source algorithm's
   double-precision reduction and its published 0.5607 ULP bound.

   Path map (same as the m1/m2 cells): |y| < 2^-12 returns 1.0f (no underflow
   flags, matching s_cosf.c); 2^-12 <= |y| < 120 takes the single-step
   multiply-subtract reduction plus the sine/cosine polynomial selected by the
   quadrant; |y| >= 120, inf and NaN lanes are range-reduced by the scalar libm
   cosf in a per-register cold dispatch (the scalar supplies Payne-Hanek
   reduction, NaN quieting and Inf EDOM).

   This translation unit defines the scalable N-type entry _ZGV8Nxv_cosf only.
   The half core prefixed cosfvec_half_m4 is file-static, so the LMUL4 and
   LMUL8 cells never link through each other's helpers. */

#include "../header/glibc.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <riscv_vector.h>

/* ---- entry names and register types of the f32 LMUL4 half core ---- */
#define CORE cosfvec_half_m4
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
   the half core onto an RVV intrinsic stem, F/D/U/I/IM/MM bind the stems to
   the cell's float, double, unsigned, signed and mask types. ---- */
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

/* Half core: pure vector body, called only after the caller has established
   that no lane needs the scalar path. */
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
  /* Polynomial phase, Horner form with the accumulator in the destination.
     vfmacc puts the dying addend in vd and needs no whole-group copy, which is
     what this cell keeps: (xr + x3*s1) + x5*s1p for the sine and
     ((c0 + c1*x2) + c2*x4) + c2p*x6 for the cosine. */
  DV x2 = D(vfmul_vv)(xr, xr, vl);
  DV x3 = D(vfmul_vv)(xs, x2, vl);
  DV x5 = D(vfmul_vv)(x3, x2, vl);
  DV s1p = D(vfmacc_vf)(D(vfmv_v_f)(p->s2, vl), p->s3, x2, vl);
  DV sinv = D(vfmacc_vv)(D(vfmacc_vf)(xs, p->s1, x3, vl), s1p, x5, vl);
  DV x4 = D(vfmul_vv)(x2, x2, vl);
  DV x6 = D(vfmul_vv)(x4, x2, vl);
  DV c2p = D(vfmacc_vf)(D(vfmv_v_f)(p->c3, vl), p->c4, x2, vl);
  DV c1p = D(vfmacc_vf)(D(vfmv_v_f)(p->c0, vl), p->c1, x2, vl);
  DV cosv = D(vfmacc_vv)(D(vfmacc_vf)(c1p, p->c2, x4, vl), c2p, x6, vl);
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

/* Half body: the cold test and the scalar fallback are inlined here, which is
   the pre-change form of the cell.  The scalar fallback is the only non-leaf
   part and only a half that actually holds a |y| >= 120 lane pays for it. */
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

/* Whole-register body: one frm switch for the call, then the two halves with
   that half's own full VLMAX. */
static __attribute__((always_inline)) inline vfloat32m8_t
cosfvec_m8_halves (vfloat32m8_t a)
{
  const size_t vl = SETVLMAX ();
  unsigned frm = COSF_CAT(CORE,_frm_rne) ();
  vfloat32m8_t out = a;
  out = __riscv_vset_v_f32m4_f32m8 (
      out, 0, COSF_CAT(CORE,_body) (__riscv_vget_v_f32m8_f32m4 (a, 0), vl));
  out = __riscv_vset_v_f32m4_f32m8 (
      out, 1, COSF_CAT(CORE,_body) (__riscv_vget_v_f32m8_f32m4 (a, 1), vl));
  COSF_CAT(CORE,_frm_restore) (frm);
  return out;
}

/* Scalable N-type entry (vector PCS): processes the complete VLMAX of the
   register group, which is 32 lanes at VLEN=128 (two full LMUL4 halves) and
   scalable for any other VLEN because each half asks for its own VLMAX. */
__attribute__((noinline,noclone,riscv_vector_cc))
vfloat32m8_t _ZGV8Nxv_cosf (vfloat32m8_t input)
{
  return cosfvec_m8_halves (input);
}
