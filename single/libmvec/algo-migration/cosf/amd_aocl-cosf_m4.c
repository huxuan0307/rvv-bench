/* SPDX-License-Identifier: BSD-3-Clause */
/* Copyright (C) 2008-2026 Advanced Micro Devices, Inc. */
/* Derived from aocl-libm-ose (amd/aocl-libm-ose) @155b5ab00879dd0d4fcf89aa602415ced5546218: src/optimized/vec/vrs4_cosf.c, vrs8_cosf.c (RVV VLA port); src/optimized/cosf.c (cold-lane scalar port) */
/* Full license text: see ../LICENSES.md */

/* amd_aocl cosf, LMUL4 VLA-nomask cell: one self-contained translation unit.

   This TU defines exactly one public symbol, _ZGV4Nxv_cosf, with the RVV
   vector calling convention.  It is vector-length agnostic: no length operand,
   the register group is processed at vsetvlmax of the cell (VLEN/32*LMUL
   lanes, 16 at VLEN=128).

   Provenance, algorithm notes and the fixed-width -> VLA mapping are in
   ../header/amd_aocl.h; the source's constant tables are defined once in
   ../common/amd_aocl/amd_aocl-cosf-tables.c and declared in that header. */

#include <stddef.h>
#include <stdint.h>
#include <riscv_vector.h>
#include "../header/amd_aocl.h"

/* ---- per-cell type and intrinsic tokens -------------------------------*/
#define AOCL_FT        f32m4
#define AOCL_UT        u32m4
#define AOCL_BT        b8
#define AOCL_FV        vfloat32m4_t
#define AOCL_UV        vuint32m4_t
#define AOCL_BV        vbool8_t
#define AOCL_SETVLMAX  __riscv_vsetvlmax_e32m4
#define AOCL_FU(u)     __riscv_vreinterpret_v_f32m4_u32m4(u)
#define AOCL_UF(u)     __riscv_vreinterpret_v_u32m4_f32m4(u)

/* ---- inlined cold-lane scalar port of this cell ------------------------
   Source and faithfulness notes: ../header/amd_aocl.h.
   ---------------------------------------------------------------------- */
/* ---- AOCL typehelper equivalents ---------------------------------------- */

static inline uint32_t
aocl_f32_bits (float x)
{
  uint32_t u;
  __builtin_memcpy (&u, &x, sizeof u);
  return u;
}

static inline float
aocl_f32_from_bits (uint32_t u)
{
  float x;
  __builtin_memcpy (&x, &u, sizeof x);
  return x;
}

static inline uint64_t
aocl_f64_bits (double x)
{
  uint64_t u;
  __builtin_memcpy (&u, &x, sizeof u);
  return u;
}

/* ---- libm_util_amd.h constants ----------------------------------------- */

#define AOCL_F32_POSBITS   0x7fffffffu
#define AOCL_F32_EXPBITS   0x7f800000u

/* Payne-Hanek reduction of |x| modulo pi/2: |x| = k*(pi/2) + r,
   region = k & 3.  The input sign is not applied here. */
static inline void
aocl_remainder_piby2_f (uint32_t axf, int *region, double *r)
{
  int      xexp = (int) (axf >> 23) - 127;
  uint64_t mant = (uint64_t) ((axf & 0x7FFFFFu) | 0x800000u) << 29;

  /* significand * two 64-bit 2/pi windows -> head + leftover fraction words */
  int      idx = 15 - (xexp >> 3);
  uint64_t w1, w2;
  __builtin_memcpy (&w1, &amd_aocl_cosf_two_by_pi_tail_P2F[idx],     8);
  __builtin_memcpy (&w2, &amd_aocl_cosf_two_by_pi_tail_P2F[idx + 8], 8);

  __uint128_t p1 = (__uint128_t) mant * w1;
  __uint128_t p2 = (__uint128_t) mant * w2 + (uint64_t) (p1 >> 64);
  uint64_t    res0 = (uint64_t) p2;
  uint64_t    res1 = (uint64_t) p1;

  int      resexp = xexp & 7;
  int      shift  = 54 - resexp;            /* pi/2 unit bit position */
  uint64_t ltb    = res0 >> shift;
  uint64_t pf     = (res0 >> (shift - 1)) & 1ULL;        /* round-up carry */

  uint64_t neg_mask = -pf;
  res0 ^= neg_mask;                         /* |1 - frac| on round-up */
  res1 ^= neg_mask;

  int ib = resexp + 10;
  res0 = (res0 << ib) >> ib;                /* fraction of one pi/2 segment */

  /* r = res0 * (pi/2 * 2^(i-54)) + res1 * (pi/2 * 2^(i-118)) */
  double rh = __builtin_fma ((double) res1, amd_aocl_cosf_slp_P2F[resexp],
                             (double) res0 * amd_aocl_cosf_sph_P2F[resexp]);
  if (pf)
    rh = -rh;

  *r      = rh;
  *region = (int) ((ltb + pf) & 3ULL);
}

/* ---- src/optimized/cosf.c ---------------------------------------------- */

/* Reduction constants. */
#define AOCL_INV_PI_2    0x1.45f306dc9c883p-1    /* 2/pi */
#define AOCL_PI2_HEAD    0x1.921fb54400000p+0    /* pi/2 head */
#define AOCL_PI2_TAIL    0x1.0b4611a626331p-34   /* pi/2 tail */
#define AOCL_ALM_SHIFT   0x1.8p52                /* round-to-integer shifter */

/* Minimax coefficients on [0, pi/4]:
 *   sin(r) = r + r^3 * (S1 + S2 r^2 + S3 r^4 + S4 r^6)
 *   cos(r) = 1 - r^2/2 + r^4 * (C1 + C2 r^2 + C3 r^4 + C4 r^6)
 */
static const double aocl_S1 = -0x1.555555498da0fp-3;
static const double aocl_S2 =  0x1.11110755d4c09p-7;
static const double aocl_S3 = -0x1.a00ee7ff9dc16p-13;
static const double aocl_S4 =  0x1.6cb68bd474643p-19;
static const double aocl_Cc1 =  0x1.55555542ef976p-5;
static const double aocl_Cc2 = -0x1.6c16b1f30ee6bp-10;
static const double aocl_Cc3 =  0x1.a00e2e56ec4d6p-16;
static const double aocl_Cc4 = -0x1.23b4eb603b655p-22;

#define AOCL_PIBY4_BITS  0x3F490FDBu     /* pi/4  as a float bit-pattern */
#define AOCL_COS_SMALL   0x3C000000u     /* 2^-7 */
#define AOCL_COLD_BITS   0x4A800000u     /* 2^22 : Cody-Waite <-> Payne-Hanek */

/* POLY_EVAL_3 from include/libm/poly.h: c1 + c2*r + (c3 + c4*r)*r^2. */
static inline double
aocl_poly_eval_3 (double r, double c1, double c2, double c3, double c4)
{
  double t1 = c1 + c2 * r;
  double t2 = c3 + c4 * r;
  double r2 = r * r;
  return t1 + r2 * t2;
}

/* Scalar optimized cosf.  Reached from the vector kernels for lanes with
   |x| > 5000000, i.e. exactly the AOCL vector/scalar split. */
static inline float
aocl_cosf_scalar (float x)
{
  uint32_t axf = aocl_f32_bits (x) & AOCL_F32_POSBITS;  /* cos is even */

  /* cosf(inf) = cosf(-inf) = cosf(NaN) = NaN (INVALID for inf and sNaN). */
  if (__builtin_expect (axf >= AOCL_F32_EXPBITS, 0))
    return (x - x) / (x - x);

  /* |x| <= pi/4 : direct cos polynomial (x*x is sign-independent). */
  if (axf <= AOCL_PIBY4_BITS)
    {
      if (__builtin_expect (axf < AOCL_COS_SMALL, 0))
        {
          double xd = (double) x;
          return (float) (1.0 - 0.5 * xd * xd);
        }
      double r  = (double) x, r2 = r * r;
      double t  = 1.0 - 0.5 * r2;
      double r4 = r2 * r2;
      return (float) (t + r4 * aocl_poly_eval_3 (r2, aocl_Cc1, aocl_Cc2,
                                                aocl_Cc3, aocl_Cc4));
    }

  /* |x| > pi/4 : work on |x|. */
  double absxd = (double) aocl_f32_from_bits (axf);

  /* reduce mod pi/2 -> (region, r). */
  int    region = 0;
  double r = 0.0;

  if (axf >= AOCL_COLD_BITS)
    {
      /* Payne-Hanek reduction on the |x| bit-pattern. */
      aocl_remainder_piby2_f (axf, &region, &r);
    }
  else
    {
      /* Two-piece Cody-Waite reduction mod pi/2. */
      double dn = __builtin_fma (absxd, AOCL_INV_PI_2, AOCL_ALM_SHIFT);
      uint64_t nm = aocl_f64_bits (dn);
      region = (int) (nm & 0x3);
      dn -= AOCL_ALM_SHIFT;
      double rhead = __builtin_fma (-dn, AOCL_PI2_HEAD, absxd);
      double rtail = dn * AOCL_PI2_TAIL;
      r = rhead - rtail;
    }

  double r2 = r * r;
  double result;
  if ((region & 1) == 0)
    {
      double t  = 1.0 - 0.5 * r2;
      double x4 = r2 * r2;
      result = t + x4 * aocl_poly_eval_3 (r2, aocl_Cc1, aocl_Cc2, aocl_Cc3,
                                         aocl_Cc4);            /* cos(r) */
      if (region == 2)
        result = -result;
    }
  else
    {
      double x3 = r2 * r;
      result = r + x3 * aocl_poly_eval_3 (r2, aocl_S1, aocl_S2, aocl_S3,
                                         aocl_S4);             /* sin(r) */
      if (region == 1)
        result = -result;
    }

  return (float) result;
}


/* -------------------------------------------------------------------------
   Constants: v4_cosf_data / v8_cosf_data of the two source files.
   ------------------------------------------------------------------------- */

/* Fast-path argument bound: bits of 5000000.0f (AOCL COSF_ARG_MAX). */
#define AOCL_COSF_ARG_MAX  0x4A989680u

/* poly_cosf[0..4]: sin(f)/f on the reduced range. */
#define AOCL_COSF_C0   0x1.p0f
#define AOCL_COSF_C1  -0x1.555548p-3f
#define AOCL_COSF_C2   0x1.110df4p-7f
#define AOCL_COSF_C3  -0x1.9f42eap-13f
#define AOCL_COSF_C4   0x1.5b2e76p-19f

#define AOCL_COSF_HALF      0x1p-1f
#define AOCL_COSF_HALF_PI   0x1.921fb6p0f
#define AOCL_COSF_INV_PI    0x1.45f306p-2f
#define AOCL_COSF_PI_HEAD  -0x1.921fb6p1f
#define AOCL_COSF_PI_TAIL1  0x1.777a5cp-24f
#define AOCL_COSF_PI_TAIL2  0x1.ee59dap-49f
#define AOCL_COSF_ALM_HUGE  0x1.8p23f

/* Upper bound on the lane count of one register group; VLEN=128 gives 4*LMUL,
   the bound also covers wider VLEN so the cold path needs no vsetvl dance. */
#define AOCL_COSF_MAXVL 256

/* -------------------------------------------------------------------------
   Intrinsic name assembly.  Each entry TU supplies the type tokens below and
   the two reinterprets that have no overload in this GCC.
   ------------------------------------------------------------------------- */
#define AOCL_OP_(a,t)       __riscv_##a##_##t
#define AOCL_OP(a,t)        AOCL_OP_(a,t)
#define AOCL_OP2_(a,t1,t2)  __riscv_##a##_##t1##_##t2
#define AOCL_OP2(a,t1,t2)   AOCL_OP2_(a,t1,t2)

#define AOCL_F(a)   AOCL_OP(a, AOCL_FT)              /* vf*_vv_f32m*        */
#define AOCL_U(a)   AOCL_OP(a, AOCL_UT)              /* vand/vsll/vxor_u32m* */
#define AOCL_UM(a)  AOCL_OP2(a, AOCL_UT, AOCL_BT)    /* vmsgtu_vx_u32m*_b*   */
#define AOCL_MM(a)  AOCL_OP(a, AOCL_BT)              /* vcpop_m_b*           */
#define AOCL_LS(a)  AOCL_OP(a, AOCL_FT)              /* vle32_v_f32m*        */

/* Vector splat of a scalar f32 constant; `vl` comes from the caller. */
#define AOCL_VS(a)  AOCL_F(vfmv_v_f)((a), vl)

/* -------------------------------------------------------------------------
   Cold path: per-lane scalar port, same split as AOCL vrs8_cosf.c.
   ------------------------------------------------------------------------- */
static __attribute__((noinline)) AOCL_FV aocl_cosf_hot (AOCL_FV, size_t);

static __attribute__((noinline)) AOCL_FV
aocl_cosf_cold (AOCL_FV x, size_t vl)
{
  AOCL_FV result = aocl_cosf_hot (x, vl);
  float  xs[AOCL_COSF_MAXVL];
  float  rs[AOCL_COSF_MAXVL];
  size_t i;

  AOCL_LS(vse32_v) (xs, x, vl);
  AOCL_LS(vse32_v) (rs, result, vl);
  for (i = 0; i < vl; ++i)
    {
      if ((aocl_f32_bits (xs[i]) & AOCL_F32_POSBITS) > AOCL_COSF_ARG_MAX)
        rs[i] = aocl_cosf_scalar (xs[i]);
    }
  return AOCL_LS(vle32_v) (rs, vl);
}

/* Cold-lane membership test, kept in the ABI entry: three vector steps that
   need no callee-saved register, so the entry stays a thin dispatcher. */
static __attribute__((always_inline)) inline int
aocl_cosf_any_cold (AOCL_FV x, size_t vl)
{
  AOCL_UV ux = AOCL_FU (x);
  AOCL_UV ax = AOCL_U(vand_vx) (ux, AOCL_F32_POSBITS, vl);
  AOCL_BV cold = AOCL_UM(vmsgtu_vx) (ax, AOCL_COSF_ARG_MAX, vl);
  return AOCL_MM(vcpop_m) (cold, vl) != 0;
}

/* -------------------------------------------------------------------------
   Vector body: pure fast range (no lane needs the scalar path).  Call-free and
   always_inline, so whichever out-of-line wrapper it lands in (aocl_cosf_hot)
   is a leaf and does not save the callee-saved vector registers.
   ------------------------------------------------------------------------- */
static __attribute__((always_inline)) inline AOCL_FV
aocl_cosf_fast (AOCL_FV x, size_t vl)
{
  AOCL_UV ux = AOCL_FU (x);

  /* The cold-lane test (|x| > COSF_ARG_MAX, unsigned so Inf/NaN too)
     lives in the dispatcher, not here. */
  AOCL_UV  ax = AOCL_U(vand_vx) (ux, AOCL_F32_POSBITS, vl);

  /* Remove sign from input. */
  AOCL_FV dinput = AOCL_UF (ax);

  /* dn = ((dinput + pi/2) * (1/pi)) + 1.5*2^23, and n = bits(dn). */
  AOCL_FV t  = AOCL_F(vfadd_vv) (dinput, AOCL_VS (AOCL_COSF_HALF_PI), vl);
  AOCL_FV dn = AOCL_F(vfmacc_vv) (AOCL_VS (AOCL_COSF_ALM_HUGE), t,
                                  AOCL_VS (AOCL_COSF_INV_PI), vl);
  AOCL_UV n  = AOCL_FU (dn);
  dn = AOCL_F(vfsub_vv) (dn, AOCL_VS (AOCL_COSF_ALM_HUGE), vl);
  dn = AOCL_F(vfsub_vv) (dn, AOCL_VS (AOCL_COSF_HALF), vl);

  /* frac = dinput - dn*pi, with pi split into head + two tails.  Each step is
     one fused multiply-add, as in the source's contracted form. */
  AOCL_FV frac = AOCL_F(vfmacc_vv) (dinput, dn,
                                    AOCL_VS (AOCL_COSF_PI_HEAD), vl);
  frac = AOCL_F(vfmacc_vv) (frac, dn, AOCL_VS (AOCL_COSF_PI_TAIL1), vl);
  frac = AOCL_F(vfmacc_vv) (frac, dn, AOCL_VS (AOCL_COSF_PI_TAIL2), vl);

  /* Check whether n is odd. */
  AOCL_UV odd = AOCL_U(vsll_vx) (n, 31, vl);

  /* POLY_EVAL_ODD_9(frac, C0, C1, C2, C3, C4):
       r2 = r*r; r4 = r2*r2;
       a0 = c2*r2 + c1;  a1 = a0*r2 + c0;
       a2 = (c3*r2 + c4*r4)*r4;  q = r*(a1 + a2); */
  AOCL_FV r2 = AOCL_F(vfmul_vv) (frac, frac, vl);
  AOCL_FV r4 = AOCL_F(vfmul_vv) (r2, r2, vl);
  AOCL_FV a0 = AOCL_F(vfmacc_vv) (AOCL_VS (AOCL_COSF_C1),
                                  AOCL_VS (AOCL_COSF_C2), r2, vl);
  AOCL_FV a1 = AOCL_F(vfmacc_vv) (AOCL_VS (AOCL_COSF_C0), a0, r2, vl);
  AOCL_FV a2 = AOCL_F(vfmacc_vv) (AOCL_F(vfmul_vv) (AOCL_VS (AOCL_COSF_C4),
                                                    r4, vl),
                                  AOCL_VS (AOCL_COSF_C3), r2, vl);
  a2 = AOCL_F(vfmul_vv) (a2, r4, vl);
  AOCL_FV q = AOCL_F(vfmul_vv) (frac, AOCL_F(vfadd_vv) (a1, a2, vl), vl);

  /* If n is odd, the result is negative (exact sign flip on the bit pattern). */
  AOCL_FV result = AOCL_UF (AOCL_U(vxor_vv) (AOCL_FU (q), odd, vl));

  return result;
}

/* Hot wrapper: out of line, call-free leaf.  The ABI entry tail-calls it after
   the cold-lane test, so the fast path never pays the non-leaf prologue. */
static __attribute__((noinline)) AOCL_FV
aocl_cosf_hot (AOCL_FV x, size_t vl)
{
  return aocl_cosf_fast (x, vl);
}

/* ABI entry body: `vl` comes from the cell's vsetvlmax. */
static __attribute__((always_inline)) inline AOCL_FV
aocl_cosf_entry (AOCL_FV x)
{
  size_t vl = AOCL_SETVLMAX ();
  if (aocl_cosf_any_cold (x, vl))
    return aocl_cosf_cold (x, vl);
  return aocl_cosf_hot (x, vl);
}

__attribute__((noinline, noclone, riscv_vector_cc))
AOCL_FV
_ZGV4Nxv_cosf (AOCL_FV x)
{
  return aocl_cosf_entry (x);
}
