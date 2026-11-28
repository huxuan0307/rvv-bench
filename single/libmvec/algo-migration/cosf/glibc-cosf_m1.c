/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2018-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/ieee754/flt-32/s_cosf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* GNU libc flt-32 cosf on RVV, LMUL1 VLA-nomask cell: the RVV widening
   kernel described in ../header/glibc.h plus this cell's ABI shells.

   This translation unit publishes the scalable N-type entry _ZGV1Nxv_cosf,
   the array entry cosfvec_m1(size_t, const float *, const float *, float *)
   and the fixed-lane native entry _ZGV1N4v_cosf (the VLEN=128 lane count of
   the f32 LMUL1 register group; higher lanes of the returned register are
   unspecified, as the released GLIBC_2.45 fixed-lane entries are).  The frm
   window is opened once around the register core, and the vector body is a
   call-free leaf while the scalar |y| >= 120 fallback lives in a separate
   noinline function, so the fast path does not pay the callee-saved vector
   register traffic that an inlined scalar libm call would force. */

#include "../header/glibc.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <riscv_vector.h>

/* ---- entry names and register types of this cell ---- */
#define ENTRY cosfvec_m1
#define CORE cosfvec_core_m1
#define NX _ZGV1Nxv_cosf
#define FIXED_NX _ZGV1N4v_cosf
#define FIXED_LANES 4
#define SETVLMAX __riscv_vsetvlmax_e32m1
#define REAL_TYPE float
#define SCALAR cosf
#define ENTRY_LOAD __riscv_vle32_v_f32m1
#define ENTRY_STORE __riscv_vse32_v_f32m1
#define FV vfloat32m1_t
#define UV vuint32m1_t
#define DV vfloat64m2_t
#define IV vint64m2_t
#define BV vbool32_t
#define FT f32m1
#define UT u32m1
#define DT f64m2
#define IT i64m2
#define BT b32
#define SETVL __riscv_vsetvl_e32m1
#define FU __riscv_vreinterpret_v_f32m1_u32m1
#define UGE __riscv_vmsgeu_vx_u32m1_b32
#define ULT __riscv_vmsltu_vx_u32m1_b32
#define WIDEN __riscv_vfwcvt_f_f_v_f64m2
#define NARROW __riscv_vfncvt_f_f_w_f32m1
#define RTZI __riscv_vfcvt_rtz_x_f_v_i64m2
#define I2F __riscv_vfcvt_f_x_v_f64m2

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
  /* Polynomial phase, Estrin form.  The degree-8-in-x cosine and sine
     polynomials are evaluated in Estrin groups instead of a Horner chain:
     the cosine becomes (c0 + c1*x2) + x4*((c2 + c3*x2) + c4*x4) and the sine
     xs + x3*((s1 + s2*x2) + s3*x4).  That keeps only the even powers x2 and x4
     live and shortens both dependency chains from four fused steps to three,
     at the cost of one extra rounding per polynomial (far below binary32
     output precision) and a wider live range for the two half-polynomials. */
  DV x2 = D(vfmul_vv)(xr, xr, vl);
  DV x4 = D(vfmul_vv)(x2, x2, vl);
  DV e0 = D(vfmacc_vf)(D(vfmv_v_f)(p->c0, vl), p->c1, x2, vl);
  DV e1 = D(vfmacc_vf)(D(vfmv_v_f)(p->c2, vl), p->c3, x2, vl);
  DV cp = D(vfmacc_vf)(e1, p->c4, x4, vl);
  DV cosv = D(vfmacc_vv)(e0, cp, x4, vl);
  DV x3 = D(vfmul_vv)(xs, x2, vl);
  DV s12 = D(vfmacc_vf)(D(vfmv_v_f)(p->s1, vl), p->s2, x2, vl);
  DV sp = D(vfmacc_vf)(s12, p->s3, x4, vl);
  DV sinv = D(vfmacc_vv)(xs, x3, sp, vl);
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

/* Hot body: noinline and call-free, so the compiler emits a leaf.  The frm
   window is handled once by the core wrapper, around the whole call. */
static __attribute__((noinline,noclone,riscv_vector_cc)) FV
COSF_CAT(CORE,_hot)(FV a, size_t vl)
{
  return COSF_CAT(CORE,_calc)(a, vl);
}

/* Cold lanes: recompute the hot result with those lanes masked to zero, then
   let the scalar libm supply the qualifying lanes (|y| >= 120).  Non-leaf on
   purpose: only a call that actually reaches here pays for it. */
static __attribute__((noinline,noclone,riscv_vector_cc)) FV
COSF_CAT(CORE,_cold_all)(FV a, size_t vl)
{
  UV ub = FU(a);
  UV ab = U(vand_vx)(ub, UINT32_C(0x7fffffff), vl);
  BV cold = UGE(ab, UINT32_C(0x42f00000), vl);
  FV safe = F(vfmerge_vfm)(a, 0.0f, cold, vl);
  FV out = COSF_CAT(CORE,_hot)(safe, vl);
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
  return F(vle32_v)(values, vl);
}

static __attribute__((always_inline)) inline FV COSF_CAT(CORE,_body)(FV a, size_t vl)
{
  UV ub = FU(a);
  UV ab = U(vand_vx)(ub, UINT32_C(0x7fffffff), vl);
  BV cold = UGE(ab, UINT32_C(0x42f00000), vl);
  if (__builtin_expect(MM(vfirst_m)(cold, vl) >= 0, 0))
    return COSF_CAT(CORE,_cold_all)(a, vl);
  return COSF_CAT(CORE,_hot)(a, vl);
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

/* ---- this cell's ABI shells ---- */

/* Array entry: one vl per iteration, no array bridge on the vector path. */
__attribute__((noinline,noclone,aligned(64)))
void ENTRY(size_t n, const REAL_TYPE *x, const REAL_TYPE *unused, REAL_TYPE *y)
{
  (void)unused;
  for (size_t pos = 0; pos < n;)
    {
      size_t vl = SETVL(n - pos);
      FV input = ENTRY_LOAD(x + pos, vl);
      FV output = CORE(input, vl);
      ENTRY_STORE(y + pos, output, vl);
      pos += vl;
    }
}

/* Scalable N-type entry (vector PCS): processes the complete VLMAX. */
__attribute__((noinline,noclone,riscv_vector_cc))
FV NX(FV input)
{
  size_t vl = SETVLMAX();
  return CORE(input, vl);
}

/* Fixed-lane native ABI entry (VLEN=128 lane count: f32 LMUL1 -> 4).  Only
   the fixed lane count is defined; higher lanes of the returned register are
   unspecified, as the released GLIBC_2.45 fixed-lane entries are. */
__attribute__((noinline,noclone,riscv_vector_cc))
FV FIXED_NX(FV input)
{
  return CORE(input, FIXED_LANES);
}
