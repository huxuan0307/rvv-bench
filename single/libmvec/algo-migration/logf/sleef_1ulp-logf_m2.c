/* SPDX-License-Identifier: BSL-1.0 */
/* Copyright (C) 2010-2025 Naoki Shibata and contributors */
/* Migrated from SLEEF src/libm/sleefsimdsp.c xlogf_u1 at commit
   7623d6cfa2712462880fa63a4d0f0b5f775d1a83 (SLEEF u10, worst case 1.0 ULP).
   Full licence text: ../COPYING.BSL-1.0 (byte-identical to the frozen
   upstream LICENSE.txt).  See ../header/sleef_1ulp-logf.h for the
   statement-by-statement map, the constant table and the special-path
   contract. */

/* LMUL2 VLA-nomask cell: _ZGV2Nxv_logf.  The entry runs at the m2 full VLMAX
   and ignores the incoming vl (nomask VLA contract). */

#include "../header/sleef_1ulp-logf.h"

#include <riscv_vector.h>
#include <stddef.h>
#include <stdint.h>

#define CORE sleef_1ulp_logf_core_m2
#define SETVLMAX __riscv_vsetvlmax_e32m2
#define FV vfloat32m2_t
#define UV vuint32m2_t
#define IV vint32m2_t
#define BV vbool16_t
#define FT f32m2
#define UT u32m2
#define IT i32m2
#define BT b16
#define FU __riscv_vreinterpret_v_f32m2_u32m2
#define UF __riscv_vreinterpret_v_u32m2_f32m2
#define UI __riscv_vreinterpret_v_u32m2_i32m2
#define IU __riscv_vreinterpret_v_i32m2_u32m2

#define LOGF_CAT_(a, b) a##b
#define LOGF_CAT(a, b) LOGF_CAT_(a, b)
#define OP_(a, t) __riscv_##a##_##t
#define OP(a, t) OP_(a, t)
#define OP2_(a, t1, t2) __riscv_##a##_##t1##_##t2
#define OP2(a, t1, t2) OP2_(a, t1, t2)
#define F(a) OP(a, FT)
#define U(a) OP(a, UT)
#define I(a) OP(a, IT)
#define CMP(a) OP2(a, UT, BT)
#define MM(a) OP(a, BT)
#define OPM2_(a, t) __riscv_##a##_##t##_mu
#define OPM_(a, t) OPM2_(a, t)
#define OPM(a) OPM_(a, FT)

/* dfadd2_vf2_vf_vf: (s, t) with s = x + y and t the exact two-sum residual. */
static __attribute__((always_inline)) inline void
LOGF_CAT(CORE, _dfadd2)
(FV *rh, FV *rl, FV x, FV y, size_t vl)
{
  FV s = F(vfadd_vv)(x, y, vl);
  FV v = F(vfsub_vv)(s, x, vl);
  *rh = s;
  *rl = F(vfadd_vv)(F(vfsub_vv)(x, F(vfsub_vv)(s, v, vl), vl),
                    F(vfsub_vv)(y, v, vl), vl);
}

/* dfadd_vf2_vf2_vf2: |x| >= |y|; lo = (((x.x - s) + y.x) + x.y) + y.y. */
static __attribute__((always_inline)) inline void
LOGF_CAT(CORE, _dfadd_pair)
(FV *rh, FV *rl, FV xh, FV xl, FV yh, FV yl, size_t vl)
{
  FV s = F(vfadd_vv)(xh, yh, vl);
  FV t = F(vfadd_vv)(F(vfsub_vv)(xh, s, vl), yh, vl);
  t = F(vfadd_vv)(t, xl, vl);
  *rh = s;
  *rl = F(vfadd_vv)(t, yl, vl);
}

/* dfadd_vf2_vf2_vf: |x| >= |y|; lo = ((x.x - s) + y) + x.y. */
static __attribute__((always_inline)) inline void
LOGF_CAT(CORE, _dfadd_vf)
(FV *rh, FV *rl, FV xh, FV xl, FV y, size_t vl)
{
  FV s = F(vfadd_vv)(xh, y, vl);
  FV t = F(vfadd_vv)(F(vfsub_vv)(xh, s, vl), y, vl);
  *rh = s;
  *rl = F(vfadd_vv)(t, xl, vl);
}

/* dfmul_vf2_vf2_vf: (s, fma(x.y, y, fmsub(x.x, y, s))). */
static __attribute__((always_inline)) inline void
LOGF_CAT(CORE, _dfmul_vf)
(FV *rh, FV *rl, FV xh, FV xl, FV y, size_t vl)
{
  FV s = F(vfmul_vv)(xh, y, vl);
  FV t = F(vfmsub_vv)(xh, y, s, vl);
  *rh = s;
  *rl = F(vfmadd_vv)(xl, y, t, vl);
}

/* dfdiv_vf2_vf2_vf2: one reciprocal and the ENABLE_FMA_SP refinement order. */
static __attribute__((always_inline)) inline void
LOGF_CAT(CORE, _dfdiv)
(FV *rh, FV *rl, FV nh, FV nl, FV dh, FV dl, size_t vl)
{
  FV one = F(vfmv_v_f)(1.0f, vl);
  FV t = F(vfrdiv_vf)(dh, 1.0f, vl);
  FV s = F(vfmul_vv)(nh, t, vl);
  FV u = F(vfmsub_vv)(t, nh, s, vl);
  FV v = F(vfnmsub_vv)(dh, t, one, vl);
  v = F(vfnmsub_vv)(dl, t, v, vl);
  FV w = F(vfmadd_vv)(nl, t, u, vl);
  *rh = s;
  /* rl = s * v + w, and s stays live as rh: put the dead w in vd so the
     whole-group copy of s that vfmadd would need disappears (same single
     rounding, bit-identical result). */
  *rl = F(vfmacc_vv)(w, v, s, vl);
}

/* Upstream xlogf_u1 body.  The caller guarantees that every lane of a is a
   positive finite non-zero f32 (the cold path has already folded the special
   lanes to exactly 1.0), so no arithmetic here can meet a NaN, a zero or a
   negative value. */
static __attribute__((always_inline)) inline FV
LOGF_CAT(CORE, _calc)
(FV a, size_t vl)
{
  const float *k = sleef_1ulp_logf_c;

  UV ix = FU(a);
  UV mag = U(vand_vx)(ix, UINT32_C(0x7fffffff), vl);
  BV sub = CMP(vmsltu_vx)(mag, UINT32_C(0x00800000), vl);

  /* Upstream o = d < FLT_MIN; d = o ? d * 2^64 : d.  Masked so the normal
     lanes cannot overflow: an unconditional multiply would raise OF|NX on
     FLT_MAX lanes and break the sticky-flag contract. */
  FV dsc = OPM(vfmul_vf)(sub, a, a, k[SLEEF_1ULP_LOGF_TWO64], vl);

  UV db = FU(dsc);

  /* Upstream e = vilogb2k(d * (1.0f/0.75f)): multiply first, then read the
     exponent field, and the helper at sleefsimdsp.c:293 is exactly that bit
     extraction, so the rounding of the product decides which reduction
     interval a lane lands in.  The multiply is kept, and lanes below 2^126
     multiply dsc directly.  Lanes at or above 2^126 take an exact halving
     first (a masked multiply, so the halving never runs on a smaller lane
     where it could land in the subnormal range and raise UF|NX; a
     power-of-two scale, so the rounded product is the one upstream forms,
     with the bias shifted by one) because the direct product can leave the
     f32 range there: upstream then reads the exponent off +inf and raises
     OF, which lanes whose contract is NX only must not do.  Only in
     that overflow window can the two spellings pick e and e+1; both give the
     same value because s = e * ln2 + ln(m) is invariant under the doubling
     of m, and the migration takes the flag-free branch. */
  BV big = CMP(vmsgeu_vx)(db, UINT32_C(0x7e800000), vl);
  BV small = MM(vmnot_m)(big, vl);
  FV half = F(vfmv_v_f)(0.0f, vl);
  half = OPM(vfmul_vf)(big, half, dsc, 0.5f, vl);
  UV pd = FU(OPM(vfmul_vf)(small, dsc, dsc, k[SLEEF_1ULP_LOGF_FOUR_THIRDS], vl));
  UV ph = FU(OPM(vfmul_vf)(big, half, half, k[SLEEF_1ULP_LOGF_FOUR_THIRDS], vl));
  IV ed = I(vsub_vx)(UI(U(vand_vx)(U(vsrl_vx)(pd, 23, vl),
                                   UINT32_C(0xff), vl)), 0x7f, vl);
  IV eh = I(vsub_vx)(UI(U(vand_vx)(U(vsrl_vx)(ph, 23, vl),
                                   UINT32_C(0xff), vl)), 0x7e, vl);
  IV e = I(vmerge_vvm)(ed, eh, big, vl);

  /* m = vldexp3(dsc, -e): integer bit-pattern addition of (-e) << 23. */
  IV q = I(vrsub_vx)(e, 0, vl);
  FV m = UF(U(vadd_vv)(db, U(vsll_vx)(IU(q), 23, vl), vl));

  /* e = o ? e - 64 : e */
  IV ef = I(vmerge_vvm)(e, I(vsub_vx)(e, 64, vl), sub, vl);
  FV ev = F(vfcvt_f_x_v)(ef, vl);

  /* s = dfmul((ln2hi, ln2lo), (float)e) */
  FV sh, sl;
  LOGF_CAT(CORE, _dfmul_vf)(&sh, &sl, F(vfmv_v_f)(k[SLEEF_1ULP_LOGF_LN2HI], vl),
                            F(vfmv_v_f)(k[SLEEF_1ULP_LOGF_LN2LO], vl), ev, vl);

  FV nh, nl, ddh, ddl;
  LOGF_CAT(CORE, _dfadd2)(&nh, &nl,
                          F(vfmv_v_f)(k[SLEEF_1ULP_LOGF_NEG_ONE], vl), m, vl);
  LOGF_CAT(CORE, _dfadd2)(&ddh, &ddl,
                          F(vfmv_v_f)(k[SLEEF_1ULP_LOGF_ONE], vl), m, vl);
  FV xh, xl;
  LOGF_CAT(CORE, _dfdiv)(&xh, &xl, nh, nl, ddh, ddl, vl);

  FV x2 = F(vfmul_vv)(xh, xh, vl);
  FV t = F(vfmv_v_f)(k[SLEEF_1ULP_LOGF_T0], vl);
  t = F(vfmadd_vv)(t, x2, F(vfmv_v_f)(k[SLEEF_1ULP_LOGF_T1], vl), vl);
  t = F(vfmadd_vv)(t, x2, F(vfmv_v_f)(k[SLEEF_1ULP_LOGF_T2], vl), vl);

  FV two = F(vfmv_v_f)(k[SLEEF_1ULP_LOGF_TWO], vl);
  LOGF_CAT(CORE, _dfadd_pair)(&sh, &sl, sh, sl,
                              F(vfmul_vv)(xh, two, vl),
                              F(vfmul_vv)(xl, two, vl), vl);
  FV prod = F(vfmul_vv)(F(vfmul_vv)(x2, xh, vl), t, vl);
  LOGF_CAT(CORE, _dfadd_vf)(&sh, &sl, sh, sl, prod, vl);

  return F(vfadd_vv)(sh, sl, vl);
}

/* Cold path: fold every special lane to exactly 1.0 with an integer merge,
   run the same arithmetic, then write the upstream result values back as
   bit constants.  No polynomial term ever sees a zero, a negative number, an
   infinity or a NaN, so the sticky flags are untouched. */
static __attribute__((noinline)) FV
LOGF_CAT(CORE, _cold)
(FV a, BV sp, size_t vl)
{
  UV folded = U(vmerge_vvm)(FU(a), U(vmv_v_x)(UINT32_C(0x3f800000), vl), sp,
                            vl);
  FV r = LOGF_CAT(CORE, _calc)(UF(folded), vl);

  UV ix = FU(a);
  UV mag = U(vand_vx)(ix, UINT32_C(0x7fffffff), vl);
  BV is_zero = CMP(vmseq_vx)(mag, 0, vl);
  BV is_neg = CMP(vmsgeu_vx)(ix, UINT32_C(0x80000000), vl);
  BV is_pinf = CMP(vmseq_vx)(ix, UINT32_C(0x7f800000), vl);
  BV is_nan = CMP(vmsgtu_vx)(mag, UINT32_C(0x7f800000), vl);
  BV bad = MM(vmor_mm)(is_neg, is_nan, vl);

  UV ob = FU(r);
  ob = U(vmerge_vvm)(ob, U(vmv_v_x)(UINT32_C(0x7fc00000), vl), bad, vl);
  ob = U(vmerge_vvm)(ob, U(vmv_v_x)(UINT32_C(0xff800000), vl), is_zero, vl);
  ob = U(vmerge_vvm)(ob, U(vmv_v_x)(UINT32_C(0x7f800000), vl), is_pinf, vl);

  /* Flag raising, kept separate from the value merges above: the contract of
     §13.2 attributes DZ to log(+-0) and NV to a negative number, -Inf or a
     signaling NaN, while a quiet NaN and +Inf pass silently.  Two masked
     operations raise exactly those two classes and only on the offending
     lanes, so no other lane's flags move and no lane's value is touched. */
  BV quiet = CMP(vmsne_vx)(U(vand_vx)(ix, UINT32_C(0x00400000), vl), 0, vl);
  BV snan = MM(vmandn_mm)(is_nan, quiet, vl);
  BV neg_num = MM(vmandn_mm)(MM(vmandn_mm)(is_neg, is_nan, vl), is_zero, vl);
  BV nv_raise = MM(vmor_mm)(neg_num, snan, vl);
  FV zero_v = F(vfmv_v_f)(0.0f, vl);
  FV flag_dz = OPM(vfrdiv_vf)(is_zero, zero_v, zero_v, 1.0f, vl);
  FV pinf_v = UF(U(vmv_v_x)(UINT32_C(0x7f800000), vl));
  FV flag_nv = OPM(vfmul_vv)(nv_raise, zero_v, pinf_v, zero_v, vl);
  /* The two probes only exist for their flags; the results are discarded by
     an empty asm that still names them, so the compiler keeps the operations
     and no lane value or other lane's flags are affected. */
  __asm__ volatile("" : : "vr"(flag_dz));
  __asm__ volatile("" : : "vr"(flag_nv));
  return UF(ob);
}

/* Entry body: one integer classification decides between the flag-free cold
   path and the pure arithmetic path. */
static __attribute__((always_inline)) inline FV
LOGF_CAT(CORE, _body)
(FV a, size_t vl)
{
  UV ix = FU(a);
  UV mag = U(vand_vx)(ix, UINT32_C(0x7fffffff), vl);
  BV is_zero = CMP(vmseq_vx)(mag, 0, vl);
  BV is_neg = CMP(vmsgeu_vx)(ix, UINT32_C(0x80000000), vl);
  BV is_nonfinite = CMP(vmsgeu_vx)(mag, UINT32_C(0x7f800000), vl);
  BV sp = MM(vmor_mm)(MM(vmor_mm)(is_zero, is_neg, vl), is_nonfinite, vl);
  FV r;
  if (__builtin_expect(MM(vfirst_m)(sp, vl) >= 0, 0))
    r = LOGF_CAT(CORE, _cold)(a, sp, vl);
  else
    r = LOGF_CAT(CORE, _calc)(a, vl);

  /* log(1) is exactly +0 in every rounding mode, but the upstream path forms
     it as a difference that yields -0 under RDN, and the double-float
     compensation plus the final (s.x + s.y) keep that sign.  Force +0 for
     x == 1 from the input bits, after the special-value and flag merges, so
     no arithmetic runs, no flag moves and every other lane is untouched. */
  BV is_one = CMP(vmseq_vx)(ix, UINT32_C(0x3f800000), vl);
  return UF(U(vmerge_vvm)(FU(r), U(vmv_v_x)(UINT32_C(0x00000000), vl), is_one,
                          vl));
}

__attribute__((noinline, noclone, riscv_vector_cc)) FV
_ZGV2Nxv_logf(FV input)
{
  size_t vl = SETVLMAX();
  return LOGF_CAT(CORE, _body)(input, vl);
}
