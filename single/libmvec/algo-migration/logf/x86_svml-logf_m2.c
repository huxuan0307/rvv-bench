/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2014-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S and sysdeps/x86_64/fpu/svml_s_logf_data.S */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* x86-64 SVML logf, AVX2 kernel -> RVV, LMUL2 VLA-nomask cell: _ZGV2Nxv_logf.

   One translation unit, one public symbol.  The kernel is the AVX2 variant, so
   the polynomial keeps the AVX2 fused sequence: the Horner chain is
   vfmadd213ps (R*p + s_k), the final correction is
   vfmadd213ps R, R, p*R (= R*R + p*R), and the reconstruction is
   vfmadd132ps Ln2, t, n (= n*Ln2 + t).  The SSE4 cell of this source keeps the
   unfused multiply/add order instead; the two variants are not interchangeable.
   The special-lane repair returns bit patterns with the flag-raising
   operations separated, and subnormal lanes run the glibc __logf binary64
   reduction that the upstream spill call would run; no scalar libm entry is
   called and no floating-point control register is written.

   Per-cell translation: every fixed-lane AVX2 instruction becomes one RVV
   intrinsic whose element/lane count is VLMAX.  The coefficients and the
   reduction constants come from the shared table declared in
   ../header/x86_svml-logf.h and defined in
   ../common/x86_svml/x86_svml-logf-tables.c.  */

#include "../header/x86_svml-logf.h"

/* ---- per-cell type parameter macro set ---- */
#define FT          f32m2
#define UT          u32m2
#define IT          i32m2
#define BT          b16
#define FV          vfloat32m2_t
#define UV          vuint32m2_t
#define IV          vint32m2_t
#define BV          vbool16_t
#define SETVLMAX    __riscv_vsetvlmax_e32m2
#define F2U(a)      __riscv_vreinterpret_v_f32m2_u32m2 (a)
#define U2F(a)      __riscv_vreinterpret_v_u32m2_f32m2 (a)
#define UI(a)       __riscv_vreinterpret_v_u32m2_i32m2 (a)
#define SYMBOL      _ZGV2Nxv_logf

/* ---- intrinsic name construction, one suffix set per cell ---- */
#define SVML_N1_(a, s, t) __riscv_##a##s##_##t
#define SVML_N1(a, s, t) SVML_N1_ (a, s, t)
#define SVML_N2_(a, s, t, m) __riscv_##a##s##_##t##_##m
#define SVML_N2(a, s, t, m) SVML_N2_ (a, s, t, m)

#define SVML_ADDF(a, s, vl)         SVML_N1 (vfadd, _vf, FT) (a, s, vl)
#define SVML_ADD(a, b, vl)          SVML_N1 (vfadd, _vv, FT) (a, b, vl)
#define SVML_SUBF(a, s, vl)         SVML_N1 (vfsub, _vf, FT) (a, s, vl)
#define SVML_MUL(a, b, vl)          SVML_N1 (vfmul, _vv, FT) (a, b, vl)
#define SVML_MULF(a, s, vl)         SVML_N1 (vfmul, _vf, FT) (a, s, vl)
#define SVML_MADDVF(d, s, a, vl)    SVML_N1 (vfmadd, _vf, FT) (d, s, a, vl)
#define SVML_MADDVV(d, a, b, vl)    SVML_N1 (vfmadd, _vv, FT) (d, a, b, vl)
#define SVML_ADDF_MU(m, d, a, s, vl) SVML_N2 (vfadd, _vf, FT, mu) (m, d, a, s, vl)
#define SVML_MSEQX(u, s, vl)        SVML_N2 (vmseq, _vx, UT, BT) (u, s, vl)
#define SVML_MVVF(s, vl)            SVML_N1 (vfmv, _v_f, FT) (s, vl)
#define SVML_MERGEU(m, a, b, vl)    SVML_N1 (vmerge, _vxm, UT) (a, b, m, vl)
#define SVML_UADD(u, s, vl)         SVML_N1 (vadd, _vx, UT) (u, s, vl)
#define SVML_USUB(u, s, vl)         SVML_N1 (vsub, _vx, UT) (u, s, vl)
#define SVML_UAND(u, s, vl)         SVML_N1 (vand, _vx, UT) (u, s, vl)
#define SVML_SRA(i, s, vl)          SVML_N1 (vsra, _vx, IT) (i, s, vl)
#define SVML_I2F(i, vl)             SVML_N1 (vfcvt, _f_x_v, FT) (i, vl)
#define SVML_MSLT(i, s, vl)         SVML_N2 (vmslt, _vx, IT, BT) (i, s, vl)
#define SVML_MAND(a, b, vl)         SVML_N1 (vmand, _mm, BT) (a, b, vl)
#define SVML_MNOT(a, vl)            SVML_N1 (vmnot, _m, BT) (a, vl)
#define SVML_FIRST(m, vl)           SVML_N1 (vfirst, _m, BT) (m, vl)
#define SVML_LOAD(p, vl)            SVML_N1 (vle32, _v, FT) (p, vl)
#define SVML_STORE(p, v, vl)        SVML_N1 (vse32, _v, FT) (p, v, vl)

/* ---- table access and bit patterns ---- */
#define SVML_C(k)   (x86_svml_logf_coeff[(k)])
#define SVML_POLY(k) (x86_svml_logf_poly[(k)])

/* opt-06 switch: 1 = Estrin over the linear coefficient pairs, 0 = Horner.
   The per-cell switch keeps the pre-optimisation body one -D away.  */
#ifndef SVML_ESTRIN
# define SVML_ESTRIN 1
#endif
#define SVML_POSINF svml_f32_bits (UINT32_C (0x7f800000))
#define SVML_NEGINF svml_f32_bits (UINT32_C (0xff800000))
#define SVML_QNAN   svml_f32_bits (UINT32_C (0x7fc00000))
#define SVML_TINY   svml_f32_bits (UINT32_C (1))  /* 2^-149, flag-only inexact probe */

typedef union { uint32_t u; float f; } svml_f32_bits_t;

static inline float
svml_f32_bits (uint32_t u)
{
  svml_f32_bits_t b;
  b.u = u;
  return b.f;
}

/* The AVX2 special mask: vpcmpgtd of _iLoRange over (u + _iHiDelta), i.e. the
   signed test (int32_t) (u + _iHiDelta) < (int32_t) _iLoRange.  Both constants
   are read from the shared table, like the two AVX2 loads.  */
static inline __attribute__ ((always_inline)) BV
svml_logf_special_mask (UV u, size_t vl)
{
  UV t = SVML_UADD (u, SVML_C (SVML_HI_DELTA), vl);
  return SVML_MSLT (UI (t), (int32_t) SVML_C (SVML_LO_RANGE), vl);
}

/* One special lane (zero, negative finite, +-Inf or NaN).  The returned value
   is a bit pattern; the flag-raising operations are separate volatile stores
   whose results are discarded, so the value path never depends on them:
     +-0            -> -Inf and divide-by-zero (1.0f / x)
     negative finite, -Inf -> qNaN and invalid (sqrt of the negative value)
     +Inf           -> +Inf, no flag
     qNaN           -> unchanged (quiet), no flag
     sNaN           -> quieted, invalid (x - x)  */
static __attribute__ ((noinline)) float
svml_logf_special_lane (float x)
{
  uint32_t b;
  __builtin_memcpy (&b, &x, sizeof b);
  uint32_t ax = b & UINT32_C (0x7fffffff);
  if (ax == 0)
    {
      volatile float dz_sink = svml_f32_bits (SVML_C (SVML_ONE)) / x;
      (void) dz_sink;
      return SVML_NEGINF;
    }
  if (ax >= UINT32_C (0x7f800000))
    {
      if (ax == UINT32_C (0x7f800000))
	{
	  if ((b & UINT32_C (0x80000000)) == 0)
	    return SVML_POSINF;
	  {
	    volatile float nv_sink = __builtin_sqrtf (x);
	    (void) nv_sink;
	  }
	  return SVML_QNAN;
	}
      if ((b & UINT32_C (0x00400000)) == 0)
	{
	  volatile float nv_sink = x - x;
	  (void) nv_sink;
	}
      return svml_f32_bits (b | UINT32_C (0x00400000));
    }
  /* Not reachable by construction: the caller routes subnormal lanes to the
     binary64 reduction and passes only zero, negative, +-Inf or NaN here.  A
     positive finite input would mean a mask bug, so it is returned unchanged
     instead of being reported as a domain error.  */
  if ((b & UINT32_C (0x80000000)) == 0)
    return x;
  {
    volatile float nv_sink = __builtin_sqrtf (x);
    (void) nv_sink;
  }
  return SVML_QNAN;
}

/* The vector special-mask test, for one lane of the repair loop.  */
static inline int
svml_logf_cold_bits (uint32_t b)
{
  int32_t t = (int32_t) (b + UINT32_C (0x00800000));
  return t < (int32_t) UINT32_C (0x01000000);
}

/* A positive subnormal lane: upstream spills it to scalar logf, and glibc
   __logf normalizes it by 2^23 (exact, raises no flag) and reduces with a
   16-entry {invc, logc} table, a three-term search polynomial and binary64
   arithmetic, narrowing once at the end (sysdeps/ieee754/flt-32/e_logf.c:61-86,
   data from e_logf_data.c).  Keeping that reduction keeps the result, the NX
   flag and the binary64 rounding of the upstream fallback; its contraction is
   pinned with explicit __builtin_fma calls (below) so the instruction sequence
   cannot drift with the compiler's -ffp-contract setting.  */
static __attribute__ ((noinline)) float
svml_logf_subnormal_lane (float x)
{
  float scaled = x * 0x1p23f;
  uint32_t ix;
  __builtin_memcpy (&ix, &scaled, sizeof ix);
  ix -= UINT32_C (23) << 23;
  uint32_t tmp = ix - UINT32_C (0x3f330000);
  uint32_t i = (tmp >> 19) & UINT32_C (15);
  int32_t k = (int32_t) tmp >> 23;
  uint32_t iz = ix - (tmp & UINT32_C (0xff800000));
  float zf;
  __builtin_memcpy (&zf, &iz, sizeof zf);
  double z = (double) zf;
  /* Contraction is pinned in source instead of being left to the compiler's
     -ffp-contract setting: every step the frozen scalar logf object contracts
     is spelled as an explicit __builtin_fma and the two steps it keeps apart
     (r*r and r+y0) stay plain '*' and '+' operations, so the emitted sequence is
     fcvt.d.s, five fmadd.d (r=invc*z-1, A1*r+A2, k*ln2+logc, A0*r2+y,
     r2*y+s), fmul.d (r2), fadd.d (s) and one fcvt.s.d - the same instructions,
     operand for operand, as the frozen sysroot object.  */
  double r = __builtin_fma (z, SVML_G_INVC (i), -1.0);
  double y = __builtin_fma (SVML_G_A1, r, SVML_G_A2);
  double y0 = __builtin_fma ((double) k, SVML_G_LN2, SVML_G_LOGC (i));
  double r2 = r * r;
  double s = r + y0;
  y = __builtin_fma (SVML_G_A0, r2, y);
  y = __builtin_fma (y, r2, s);
  return (float) y;
}

/* Spill repair, out of line like the assembly spill loops.  Every lane in the
   special mask is recomputed from its own input, so the hot body's placeholder
   (0.0 from the merged 1.0) never survives: subnormal lanes run the binary64
   reduction of the scalar fallback, the remaining special lanes take the
   bit-pattern path with separated flag probes.  */
static __attribute__ ((noinline)) FV
svml_logf_repair (FV x, FV y, size_t vl)
{
  float xs[vl], ys[vl];
  SVML_STORE (xs, x, vl);
  SVML_STORE (ys, y, vl);
  for (size_t i = 0; i < vl; ++i)
    {
      uint32_t b;
      __builtin_memcpy (&b, &xs[i], sizeof b);
      if (!svml_logf_cold_bits (b))
	continue;
      if ((b - UINT32_C (1)) < UINT32_C (0x007fffff))
	ys[i] = svml_logf_subnormal_lane (xs[i]);
      else
	ys[i] = svml_logf_special_lane (xs[i]);
    }
  return SVML_LOAD (ys, vl);
}

/* The AVX2 hot body.  Every lane in the special mask enters with the 1.0
   bit pattern (exact through the whole pipeline, so it raises no flag) and is
   replaced by the repair loop afterwards; all other lanes run the reduction
   unchanged.  */
static inline __attribute__ ((always_inline)) FV
svml_logf_hot (FV x, BV cold, size_t vl)
{
  UV u = F2U (x);
  UV keep = SVML_MERGEU (cold, u, UINT32_C (0x3f800000), vl);
  FV y = U2F (keep);
  UV v = SVML_USUB (F2U (y), SVML_C (SVML_BRK), vl);
  IV n = SVML_SRA (UI (v), 23, vl);
  UV mant = SVML_UADD (SVML_UAND (v, SVML_C (SVML_OFF), vl),
		      SVML_C (SVML_BRK), vl);
  FV nf = SVML_I2F (n, vl);
  FV m = U2F (mant);
  FV r = SVML_SUBF (m, svml_f32_bits (SVML_C (SVML_ONE)), vl);
#if SVML_ESTRIN
  /* opt-06: Estrin over the four linear coefficient pairs in r.  r^2 and r^4
     are the only power vectors; the pairs e0..e3 are independent, so the
     dependency chain is pairs -> r^2 combine -> r^4 combine instead of the
     seven serial Horner steps.  SVML_ESTRIN=0 keeps the Horner body.  */
  FV r2 = SVML_MUL (r, r, vl);
  FV r4 = SVML_MUL (r2, r2, vl);
  FV e0 = SVML_MADDVV (SVML_MVVF (SVML_POLY (SVML_S2), vl), r,
		       SVML_MVVF (SVML_POLY (SVML_S1), vl), vl);
  FV e1 = SVML_MADDVV (SVML_MVVF (SVML_POLY (SVML_S4), vl), r,
		       SVML_MVVF (SVML_POLY (SVML_S3), vl), vl);
  FV e2 = SVML_MADDVV (SVML_MVVF (SVML_POLY (SVML_S6), vl), r,
		       SVML_MVVF (SVML_POLY (SVML_S5), vl), vl);
  FV e3 = SVML_MADDVV (SVML_MVVF (SVML_POLY (SVML_S8), vl), r,
		       SVML_MVVF (SVML_POLY (SVML_S7), vl), vl);
  FV h0 = SVML_MADDVV (e1, r2, e0, vl);
  FV h1 = SVML_MADDVV (e3, r2, e2, vl);
  FV p = SVML_MADDVV (h1, r4, h0, vl);
  FV t = SVML_MADDVV (p, r2, r, vl);
#else
  FV p = SVML_MVVF (SVML_POLY (SVML_S8), vl);
  p = SVML_MADDVV (p, r, SVML_MVVF (SVML_POLY (SVML_S7), vl), vl);
  p = SVML_MADDVV (p, r, SVML_MVVF (SVML_POLY (SVML_S6), vl), vl);
  p = SVML_MADDVV (p, r, SVML_MVVF (SVML_POLY (SVML_S5), vl), vl);
  p = SVML_MADDVV (p, r, SVML_MVVF (SVML_POLY (SVML_S4), vl), vl);
  p = SVML_MADDVV (p, r, SVML_MVVF (SVML_POLY (SVML_S3), vl), vl);
  p = SVML_MADDVV (p, r, SVML_MVVF (SVML_POLY (SVML_S2), vl), vl);
  p = SVML_MADDVV (p, r, SVML_MVVF (SVML_POLY (SVML_S1), vl), vl);
  /* r + r^2 * P with r^2 off the Horner chain, see the m4 cell.  */
  FV r2 = SVML_MUL (r, r, vl);
  FV t = SVML_MADDVV (p, r2, r, vl);
#endif
  FV res = SVML_MADDVF (nf, svml_f32_bits (SVML_C (SVML_LN2)), t, vl);
  /* Inexact-result contract: log (x) is transcendental for every positive
     finite x other than 1.0, but the reduction is exact for exact powers of
     two, where the source's polynomial raises no inexact flag either.  The
     2^-149 addend below raises NX for exactly those lanes.  Its result goes to
     a separate register that is consumed by an empty asm and never returned:
     the value path stays the unmodified res, so no rounding direction can be
     pushed by one ULP (under RUP, x = 2.0 keeps the exact f32 ln2).  Masked-off
     lanes raise nothing, and x == 1.0 (result +0, empty flag set) stays masked
     off.  */
  BV nx = SVML_MAND (SVML_MNOT (cold, vl),
		     SVML_MNOT (SVML_MSEQX (u, UINT32_C (0x3f800000), vl), vl), vl);
  FV nx_flag_probe = SVML_ADDF_MU (nx, res, res, SVML_TINY, vl);
  __asm__ volatile ("" : : "vr" (nx_flag_probe));
  return res;
}

/* opt-03 per-cell switch: 0 keeps the pre-split entry shape (the entry inlines
   the hot body and carries the cold repair call site).  This cell takes the
   split, so the switch only documents how a zero-benefit cell can opt out and
   keep its pre-state object.  */
#ifndef SVML_LEAF_HOT
# define SVML_LEAF_HOT 1
#endif

#if SVML_LEAF_HOT
/* Hot body, out of line and call-free.  The entry only dispatches, so the
   compiler keeps a leaf here and saves only the vector registers this path
   really writes; the cold repair call no longer forces the whole callee-saved
   set on the fast path.  */
static __attribute__ ((noinline)) FV
svml_logf_hot_leaf (FV x, size_t vl)
{
  UV u = F2U (x);
  BV cold = svml_logf_special_mask (u, vl);
  FV y = svml_logf_hot (x, cold, vl);
  /* glibc returns +0 for x == 1.0 before evaluating the polynomial
     (e_logf.c:39-42; the frozen object branches to `fmv.w.x fa0,zero`).  The
     reduction is exact there but its last steps sum opposite-signed zeros,
     which rounds to -0 under RDN, so select the +0 bit pattern after the
     special-value merge.  An integer merge adds no flag and leaves the NX
     probe untouched.  */
  BV one = SVML_MSEQX (u, UINT32_C (0x3f800000), vl);
  return U2F (SVML_MERGEU (one, F2U (y), UINT32_C (0), vl));
}

/* Cold-lane handling: recompute the hot result and let the scalar repair fix
   the qualifying lanes.  Non-leaf on purpose; only this path pays the
   callee-saved saves.  */
static __attribute__ ((noinline)) FV
svml_logf_cold_all (FV x, size_t vl)
{
  FV y = svml_logf_hot_leaf (x, vl);
  return svml_logf_repair (x, y, vl);
}
#endif

/* Public scalable (VLA) unmasked entry (vector PCS): dispatch the cold lanes
   to the repair path and the hot lanes to the leaf body, so the fast path
   never carries the cold call site.  SVML_LEAF_HOT=0 keeps the pre-split
   shape instead (hot body inlined, cold call site in the entry).  This is the
   cell's only public symbol.  */
__attribute__ ((noinline, noclone, riscv_vector_cc))
FV SYMBOL (FV input)
{
  size_t vl = SETVLMAX ();
#if SVML_LEAF_HOT
  UV u = F2U (input);
  BV cold = svml_logf_special_mask (u, vl);
  if (__builtin_expect (SVML_FIRST (cold, vl) >= 0, 0))
    return svml_logf_cold_all (input, vl);
  return svml_logf_hot_leaf (input, vl);
#else
  UV u = F2U (input);
  BV cold = svml_logf_special_mask (u, vl);
  FV y = svml_logf_hot (input, cold, vl);
  if (__builtin_expect (SVML_FIRST (cold, vl) >= 0, 0))
    y = svml_logf_repair (input, y, vl);
  /* See the hot-leaf comment above: select the +0 bit pattern for x == 1.0.  */
  BV one = SVML_MSEQX (u, UINT32_C (0x3f800000), vl);
  return U2F (SVML_MERGEU (one, F2U (y), UINT32_C (0), vl));
#endif
}
