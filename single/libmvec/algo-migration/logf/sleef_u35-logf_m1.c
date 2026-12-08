/* SPDX-License-Identifier: BSL-1.0 */
/* Copyright (C) 2010-2025 Naoki Shibata and contributors */
/* Migrated from SLEEF src/libm/sleefsimdsp.c xlogf at commit
   7623d6cfa2712462880fa63a4d0f0b5f775d1a83 (SLEEF u35, worst case 3.5 ULP).
   Licence, provenance, the constant table and the special-path map live in
   ../header/sleef_u35-logf.h. */

/* LMUL1 VLA-nomask cell: _ZGV1Nxv_logf.  The entry runs at the m1 full VLMAX
   and ignores the incoming vl (nomask VLA contract).  This translation unit is
   self-contained: its helpers are file-static and renamed for this cell, and
   the only thing it shares with the other three cells is the pure constant
   table in ../../common/sleef_u35/sleef_u35-logf-tables.c. */

#include <riscv_vector.h>
#include <stddef.h>
#include <stdint.h>

#include "../header/sleef_u35-logf.h"

#define CF(name) sleef_u35_logf_m1_##name
#define VLM __riscv_vsetvlmax_e32m1
#define FV vfloat32m1_t
#define UV vuint32m1_t
#define IV vint32m1_t
#define BV vbool32_t
#define FT f32m1
#define UT u32m1
#define IT i32m1
#define BT b32

#define CAT_(a, b) a##_##b
#define CAT(a, b) CAT_(a, b)
#define OP_(a, t) __riscv_##a##_##t
#define OP(a, t) OP_(a, t)
#define CMP_(a, t1, t2) __riscv_##a##_##t1##_##t2
#define CMP(a, t1, t2) CMP_(a, t1, t2)
#define MU_(a, t) __riscv_##a##_##t##_mu
#define MU(a, t) MU_(a, t)
/* F: f32 op, U: u32 op, I: i32 op, C: compare producing a lane mask,
   M: mask op, FM: masked f32 op (mask-off lanes raise no flags). */
#define F(a) OP(a, FT)
#define U(a) OP(a, UT)
#define I(a) OP(a, IT)
#define C(a) CMP(a, UT, BT)
#define M(a) OP(a, BT)
#define FM(a) MU(a, FT)

#define FU __riscv_vreinterpret_v_f32m1_u32m1
#define UF __riscv_vreinterpret_v_u32m1_f32m1
#define UI __riscv_vreinterpret_v_u32m1_i32m1
#define IU __riscv_vreinterpret_v_i32m1_u32m1

/* opt-06 Estrin switch.  1 restructures the five-term Horner chain below into
   one Estrin grouping of the same polynomial: y2 = x2*x2 is formed once, the
   quadratic half (T4*x2 + T3)*x2 + T2 and the linear half T1*x2 + T0 are
   evaluated independently and combined as upper*y2 + lower.  The regrouping is
   algebraically identical and keeps the constant and linear coefficients in a
   single fused step; 0 keeps the upstream Horner chain byte for byte, which is
   the per-cell rollback for a cell whose measurement rejects the regrouping. */
#ifndef SLEEF_U35_LOGF_ESTRIN
# define SLEEF_U35_LOGF_ESTRIN 1
#endif


/* Upstream xlogf body.  The caller guarantees that every lane of d is a
   positive finite non-zero f32 (the special lanes have already been folded to
   exactly 1.0), so no statement here can meet a NaN, a zero or a negative
   value, and the only sticky flag the whole kernel can raise is NX. */
static __attribute__((always_inline)) inline FV
CF(main) (FV a, BV nxm, size_t vl)
{
  const float *c = sleef_u35_logf_c;

  UV ix = FU(a);
  UV mag = U(vand_vx)(ix, UINT32_C(0x7fffffff), vl);
  BV sub = C(vmsltu_vx)(mag, UINT32_C(0x00800000), vl);

  /* Upstream o = d < FLT_MIN; d = o ? d * 2^64 : d.  The multiply is masked:
     applying it to every lane would overflow the normal lanes and raise
     OF|NX where the contract expects NX only.  A power-of-two scale of a
     subnormal is exact, so the scaled lanes see no flag of their own. */
  FV d = FM(vfmul_vf)(sub, a, a, c[SLEEF_U35_LOGF_TWO64], vl);

  /* Upstream e = vilogb2k(d * (1.0f/0.75f)).  For d >= 1.5 * 2^127 the
     product overflows to +inf whose exponent field is 0xff, i.e.
     vilogb2k(+inf) = 128, so the upstream value of e is the correct one while
     the overflow flag is spurious.  Lanes at or above 2^126 are therefore
     reduced on the exact d/2 and biased by one: m and e come out bit-identical
     to upstream with no overflow.  Ordinary lanes (d < 2^126) multiply 4/3
     directly, which cannot overflow. */
  UV db = FU(d);
  BV big = C(vmsgeu_vx)(db, UINT32_C(0x7e800000), vl);
  BV nrm = M(vmnot_m)(big, vl);
  FV half = FM(vfmul_vf)(big, d, d, c[SLEEF_U35_LOGF_HALF], vl);
  UV pd = FU(FM(vfmul_vf)(nrm, d, d, c[SLEEF_U35_LOGF_FOUR_THIRDS], vl));
  UV ph = FU(FM(vfmul_vf)(big, half, half, c[SLEEF_U35_LOGF_FOUR_THIRDS], vl));
  UV xd = U(vand_vx)(U(vsrl_vx)(pd, 23, vl), UINT32_C(0xff), vl);
  UV xh = U(vand_vx)(U(vsrl_vx)(ph, 23, vl), UINT32_C(0xff), vl);

  /* e = vilogb2k(...) with the upstream bias 0x7f for the ordinary lanes and
     0x7e for the halved lanes, whose exponent is one higher. */
  IV e = I(vmerge_vvm)(I(vsub_vx)(UI(xd), 127, vl),
                       I(vsub_vx)(UI(xh), 126, vl), big, vl);

  /* m = vldexp3(d, -e): the upstream bit-pattern add of (q << 23).  The base
     pattern is d for the ordinary lanes and d/2 for the halved ones, so the
     per-lane quotient q = -(e-1) on those lanes makes one add serve both, and
     the 32-bit modular sum is the same bit pattern upstream builds. */
  IV ne = I(vneg_v)(e, vl);
  IV q = I(vmerge_vvm)(ne, I(vadd_vx)(ne, 1, vl), big, vl);
  UV base = U(vmerge_vvm)(db, FU(half), big, vl);
  FV m = UF(U(vadd_vv)(base, U(vsll_vx)(IU(q), 23, vl), vl));

  /* Upstream e = o ? e - 64 : e; the pre-scaled lanes lose their 2^64. */
  IV ef = I(vmerge_vvm)(e, I(vsub_vx)(e, 64, vl), sub, vl);
  FV ev = F(vfcvt_f_x_v)(ef, vl);

  /* x = (m - 1) / (1 + m); x2 = x * x; the upstream five-term Horner chain
     with vmla fused as ENABLE_FMA_SP defines it; then ln 2 * e. */
  FV one = F(vfmv_v_f)(c[SLEEF_U35_LOGF_ONE], vl);

  /* NX probe.  The contract asks NX for every positive finite lane except
     1.0, but this kernel is exact on a lane whose reduced mantissa m is
     exactly 1.0 (a power-of-two input: x = 0, every Horner step and e*ln2 are
     exact), so the hardware raises nothing there.  The lanes of that class are
     multiplied by T4 = 0x1.ea0d20p-3f twice under a mask: an odd-mantissa m
     makes the first product round, and m = 1.0 makes the second one round
     because T4*T4 needs 43 significand bits.  Both products stay inside
     [0.03, 0.4], so no lane can overflow or underflow, and only NX is raised.
     Masked-off lanes evaluate the exact 1.0 * T4 instead, so they keep their
     flags; the results never reach the numeric or the output path and are
     discarded by the empty asm below (registered in the header). */
  FV t4_v = F(vfmv_v_f)(c[SLEEF_U35_LOGF_T4], vl);
  FV nx1 = FM(vfmul_vv)(nxm, one, m, t4_v, vl);
  FV flag_nx = FM(vfmul_vv)(nxm, one, nx1, t4_v, vl);
  __asm__ volatile("" : : "vr"(flag_nx));
  FV x = F(vfdiv_vv)(F(vfsub_vv)(m, one, vl), F(vfadd_vv)(one, m, vl), vl);
  FV x2 = F(vfmul_vv)(x, x, vl);
#if SLEEF_U35_LOGF_ESTRIN
  /* Estrin: t = ((T4*x2 + T3)*x2 + T2) * y2 + (T1*x2 + T0), y2 = x2*x2.
     Same five-term polynomial, association order changed (opt-06). */
  FV y2 = F(vfmul_vv)(x2, x2, vl);
  FV t_lo = F(vfmadd_vv)(F(vfmv_v_f)(c[SLEEF_U35_LOGF_T1], vl), x2,
                         F(vfmv_v_f)(c[SLEEF_U35_LOGF_T0], vl), vl);
  FV t_hi = F(vfmadd_vv)(F(vfmv_v_f)(c[SLEEF_U35_LOGF_T4], vl), x2,
                         F(vfmv_v_f)(c[SLEEF_U35_LOGF_T3], vl), vl);
  t_hi = F(vfmadd_vv)(t_hi, x2, F(vfmv_v_f)(c[SLEEF_U35_LOGF_T2], vl), vl);
  FV t = F(vfmadd_vv)(t_hi, y2, t_lo, vl);
#else
  /* Upstream Horner chain, byte for byte. */
  FV t = F(vfmv_v_f)(c[SLEEF_U35_LOGF_T4], vl);
  t = F(vfmadd_vv)(t, x2, F(vfmv_v_f)(c[SLEEF_U35_LOGF_T3], vl), vl);
  t = F(vfmadd_vv)(t, x2, F(vfmv_v_f)(c[SLEEF_U35_LOGF_T2], vl), vl);
  t = F(vfmadd_vv)(t, x2, F(vfmv_v_f)(c[SLEEF_U35_LOGF_T1], vl), vl);
  t = F(vfmadd_vv)(t, x2, F(vfmv_v_f)(c[SLEEF_U35_LOGF_T0], vl), vl);
#endif
  FV le = F(vfmul_vf)(ev, c[SLEEF_U35_LOGF_LN2], vl);
  return F(vfmadd_vv)(x, t, le, vl);
}

/* One integer classification decides the cold lanes; the ordinary lanes run
   the arithmetic kernel above, which carries their NX (and the probe for the
   lanes where the kernel happens to be exact). */
static __attribute__((always_inline)) inline FV
CF(body) (FV a, size_t vl)
{
  UV ix = FU(a);
  UV mag = U(vand_vx)(ix, UINT32_C(0x7fffffff), vl);
  BV is_zero = C(vmseq_vx)(mag, 0, vl);
  BV neg = C(vmsgeu_vx)(ix, UINT32_C(0x80000000), vl);
  BV not_finite = C(vmsgeu_vx)(mag, UINT32_C(0x7f800000), vl);
  BV is_nan = C(vmsgtu_vx)(mag, UINT32_C(0x7f800000), vl);
  BV is_pinf = C(vmseq_vx)(ix, UINT32_C(0x7f800000), vl);
  BV is_one = C(vmseq_vx)(ix, UINT32_C(0x3f800000), vl);
  BV quiet = C(vmsne_vx)(U(vand_vx)(ix, UINT32_C(0x00400000), vl), 0, vl);

  /* Fold every lane that is not a positive finite non-one value to exactly
     1.0, whose whole kernel path is exact and flag-free, and run one
     arithmetic kernel over all lanes.  The special results are written back
     from bit constants below. */
  BV spec = M(vmor_mm)(M(vmor_mm)(is_zero, neg, vl), not_finite, vl);
  /* NX class: positive, finite, non-zero and not exactly 1.0.  Every other
     lane's contract excludes NX, so the kernel and the probe leave it alone. */
  BV nxm = M(vmandn_mm)(M(vmnot_m)(spec, vl), is_one, vl);
  UV folded = U(vmerge_vvm)(ix, U(vmv_v_x)(UINT32_C(0x3f800000), vl), spec, vl);
  FV r = CF(main) (UF(folded), nxm, vl);

  /* Upstream: x = vsel(vispinf(d), +inf, x); x = vsel(d < 0 || isnan(d), NaN,
     x); x = vsel(d == 0, -inf, x).  The three lane sets are disjoint with the
     quiet-NaN set, so the merge order is free; log(1) is exactly +0 and is
     pinned from the input bits. */
  UV ob = FU(r);
  BV neg_nz = M(vmandn_mm)(neg, is_zero, vl);
  BV nan_out = M(vmor_mm)(is_nan, neg_nz, vl);
  ob = U(vmerge_vvm)(ob, U(vmv_v_x)(UINT32_C(0x7fc00000), vl), nan_out, vl);
  ob = U(vmerge_vvm)(ob, U(vmv_v_x)(UINT32_C(0xff800000), vl), is_zero, vl);
  ob = U(vmerge_vvm)(ob, U(vmv_v_x)(UINT32_C(0x7f800000), vl), is_pinf, vl);
  ob = U(vmerge_vvm)(ob, U(vmv_v_x)(UINT32_C(0x00000000), vl), is_one, vl);
  r = UF(ob);

  /* Sticky flags of the cold lanes.  log(+-0) = -inf raises DZ, a negative
     finite operand or -inf and a signaling NaN raise NV; a quiet NaN and +inf
     raise nothing.  Masked-off lanes do not touch fflags, so each is raised by
     one dedicated op over its own lanes only, and both results are discarded
     (registered in the header) so they can never reach the output path. */
  BV nv_lane = M(vmor_mm)(M(vmandn_mm)(neg_nz, is_nan, vl),
                          M(vmandn_mm)(is_nan, quiet, vl), vl);
  FV zero_v = F(vfmv_v_f)(0.0f, vl);
  FV pinf_v = UF(U(vmv_v_x)(UINT32_C(0x7f800000), vl));
  FV flag_dz = FM(vfrdiv_vf)(is_zero, zero_v, zero_v, 1.0f, vl);
  FV flag_nv = FM(vfmul_vv)(nv_lane, zero_v, pinf_v, zero_v, vl);
  __asm__ volatile("" : : "vr"(flag_dz));
  __asm__ volatile("" : : "vr"(flag_nv));
  return r;
}

__attribute__((noinline, noclone, riscv_vector_cc)) FV
_ZGV1Nxv_logf(FV input)
{
  size_t vl = VLM();
  return CF(body) (input, vl);
}
