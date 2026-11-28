/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2022-2023 Alexei Sibidanov */
/* Derived from CORE-MATH src/binary32/cos/cosf.c, commit f6c0c3704b636e511e896beb638288218a8d2425 */
/* Full license text: see ../LICENSES.md */

/* Correctly-rounded binary32 cosine, vectorized RVV port of CORE-MATH cr_cosf().

   Algorithm source
   ----------------
   CORE-MATH src/binary32/cos/cosf.c, commit
   f6c0c3704b636e511e896beb638288218a8d2425 (2026-11 snapshot kept under
   .dsh/libmvec-ref/core-math).  Copyright (c) 2022-2023 Alexei Sibidanov.
   The scalar helpers below (cm_rbig(),
   cm_as_cosf_database(), cm_as_cosf_big()) are carried over from that file with
   only name/prefix changes so that the difficult-argument semantics stay
   identical; see ../LICENSES.md for the licence and provenance note.

   Structure of this port
   ----------------------
   The scalar source has three argument classes:

     |x| <  2^-11                -> 0.5f * fmaf(x, -x, 2.0f)   (exact for all
                                   rounding modes, no range reduction)
     |x| <= 2^26                -> one-shot reduction by pi/16 with 16/pi in
                                   double (two variants: "rltl0" with a
                                   53-bit coefficient and no low term for
                                   |x| < 0x1.a41896p+3, "rltl" with a
                                   8-hex-digit high part plus a low correction
                                   term otherwise), then a degree-4 polynomial
                                   on the reduced argument and a cos/sin table
                                   lookup at ia & 31
     |x| >  2^26, Inf, NaN      -> as_cosf_big(): 128-bit integer product /
                                   carry chain (rbig) for the reduction plus a
                                   small table of hard-wired hard cases

   The first two classes are vectorized lane-wise in the f64 domain (float ->
   double widening keeps the reference's double intermediates).  The third
   class is *not* vectorized: it needs 128-bit multiply/carry propagation and
   variable shifts, so those lanes run the reference's own scalar code
   (cm_as_cosf_big()) one lane at a time.  No libm entry point is called on any
   path (no cosf/sinf/fmaf/round/trunc imports).

   Register-width note (LMUL m4/m8)
   --------------------------------
   A f32 group of LMUL N widens to a f64 group of LMUL 2N, and e64m8 is the
   widest f64 group available, so the f64 part of this kernel is written for
   N in {1,2,4} only.  The m8 entry therefore splits its f32m8 argument into two
   f32m4 halves (vlmul_trunc + vslidedown), runs the same f64m8 body on each
   half and stitches the halves back together with vlmul_ext + vslideup.  The
   m8 grid is still one independent translation unit and one independent
   _ZGV8Nxv_cosf symbol; only the register-group surgery is shared.

   Instantiation
   -------------
   This file is one self-contained cell: it opens by defining its own macro set
       CM_N     f32 LMUL of the vector body (1, 2 or 4)
       CM_D     f64 LMUL of the vector body (2*CM_N)
       CM_BITS  mask-type suffix of the body (32/16/8 for CM_N = 1/2/4)
   includes ../header/core-math.h for the constant-table declarations and
   defines its own _ZGV{L}Nxv_cosf.  Everything below is `static`, so the four
   cells have no shared symbols.
*/

#define CM_N 4
#define CM_D 8
#define CM_BITS 8

#include <stdint.h>
#include <riscv_vector.h>
#include "../header/core-math.h"

/* ------------------------------------------------------------------ */
/* Scalar helpers: verbatim from the CORE-MATH reference, cm_ prefixed. */
/* ------------------------------------------------------------------ */

typedef union { float f; uint32_t u; } cm_b32u32_u;
typedef union { double f; uint64_t u; } cm_b64u64_u;
typedef unsigned __int128 cm_u128;
typedef uint64_t cm_u64;

/* Payne-Hanek style reduction for |x| > 2^26: 32x64 -> 128 bit products with
   the carry chain merged into the next product (reference rbig()). */
static double __attribute__((noinline))
cm_rbig (uint32_t u, int *q)
{
  static const cm_u64 ipi[] = {0xfe5163abdebbc562, 0xdb6295993c439041,
                               0xfc2757d1f534ddc0, 0xa2f9836e4e441529};
  int e = (u>>23)&0xff, i;
  cm_u64 m = (u&(~0u>>9))|1<<23;
  cm_u128 p0 = (cm_u128)m*ipi[0];
  cm_u128 p1 = (cm_u128)m*ipi[1]; p1 += p0>>64;
  cm_u128 p2 = (cm_u128)m*ipi[2]; p2 += p1>>64;
  cm_u128 p3 = (cm_u128)m*ipi[3]; p3 += p2>>64;
  cm_u64 p3h = p3>>64, p3l = p3, p2l = p2, p1l = p1;
  int64_t a;
  int k = e-124, s = k-23;
  /* in cm_cosf(), rbig() is called in the case 127+28 <= e < 0xff
     thus 155 <= e <= 254, which yields 28 <= k <= 127 and 5 <= s <= 104 */
  if (s<64) {
    i = p3h<<s|p3l>>(64-s);
    a = p3l<<s|p2l>>(64-s);
  } else if(s==64) {
    i = p3l;
    a = p2l;
  } else { /* s > 64 */
    i = p3l<<(s-64)|p2l>>(128-s);
    a = p2l<<(s-64)|p1l>>(128-s);
  }
  int sgn = u; sgn >>= 31;
  int64_t sm = a>>63;
  i -= sm;
  double z = (a^sgn)*0x1p-64;
  i = (i^sgn) - sgn;
  *q = i;
  return z;
}

/* Hard-wired arguments for which the double evaluation is not provably
   correctly rounded (reference as_cosf_database()). */
static float __attribute__((noinline))
cm_as_cosf_database (float x, double r)
{
  cm_b32u32_u t = {.f = x};
  uint32_t ax = t.u&(~0u>>1);
  for(unsigned i=0; i<sizeof(core_math_cosf_st)/sizeof(core_math_cosf_st[0]); i++)
    if(__builtin_expect(core_math_cosf_st[i].uarg == ax, 0))
      return core_math_cosf_st[i].rh + core_math_cosf_st[i].rl;
  return r;
}

/* |x| > 2^26 (also Inf and NaN): reference as_cosf_big(), scalar, one lane. */
static float __attribute__((noinline))
cm_as_cosf_big (float x)
{
  cm_b32u32_u t = {.f = x};
  uint32_t ax = t.u<<1;
  if(__builtin_expect(ax>=0xffu<<24, 0)){ // nan or +-inf
    if(ax<<8) return x + x; // nan
    /* The reference writes 0.0f/0.0f so that FE_INVALID is raised at run time
       while the returned value is a quiet NaN.  A volatile divisor keeps the
       division in the instruction stream: a folded NaN constant would lose the
       exception and the library would report a spurious exact result. */
    volatile float zero = 0.0f;
    return zero / zero;
  }
  int ia;
  double z = cm_rbig(t.u, &ia);
  double z2 = z*z, z4 = z2*z2;
  double aa = (core_math_cosf_ba[0] + z2*core_math_cosf_ba[1]) + z4*(core_math_cosf_ba[2] + z2*core_math_cosf_ba[3]);
  double bb = (core_math_cosf_bb[0] + z2*core_math_cosf_bb[1]) + z4*(core_math_cosf_bb[2] + z2*core_math_cosf_bb[3]);
  double s0 = core_math_cosf_tb[(ia+8u)&31], c0 = core_math_cosf_tb[ia&31];
  double r = c0 + z*(aa*s0 - bb*(z*c0));
  cm_b64u64_u tr = {.f = r}; cm_u64 tail = (tr.u + 6)&(~(cm_u64)0>>36);
  if(__builtin_expect(tail<=12, 0)) return cm_as_cosf_database(x, r);
  return r;
}

/* ------------------------------------------------------------------ */
/* Vector body (one instantiation per f32 LMUL that the grids need).    */
/* ------------------------------------------------------------------ */

#define CM_CAT2_(a,b) a##b
#define CM_CAT_(a,b) CM_CAT2_(a,b)

/* f32 group (LMUL = CM_N) */
#define CM_F32V   CM_CAT_(CM_CAT_(vfloat32m, CM_N), _t)
#define CM_vle32        CM_CAT_(__riscv_vle32_v_f32m, CM_N)
#define CM_vse32        CM_CAT_(__riscv_vse32_v_f32m, CM_N)
#define CM_vfmv32       CM_CAT_(__riscv_vfmv_v_f_f32m, CM_N)
#define CM_vfneg32      CM_CAT_(__riscv_vfneg_v_f32m, CM_N)
#define CM_vfmul32f     CM_CAT_(__riscv_vfmul_vf_f32m, CM_N)
#define CM_vmerge32     CM_CAT_(__riscv_vmerge_vvm_f32m, CM_N)
#define CM_vfmacc32m    CM_CAT_(CM_CAT_(__riscv_vfmacc_vv_f32m, CM_N), _m)
/* opt-03: f32-domain classification for the entry dispatcher.  The mask type
   of an f32 group of LMUL N (vbool 32/N) equals that of the f64 group 2N. */
#define CM_F32MASK(name)  CM_CAT_(CM_CAT_(name, CM_N), CM_CAT_(_b, CM_BITS))
#define CM_vmfne32v     CM_F32MASK (__riscv_vmfne_vv_f32m)
#define CM_vmfgt32f     CM_F32MASK (__riscv_vmfgt_vf_f32m)
#define CM_vfabs32      CM_CAT_(__riscv_vfabs_v_f32m, CM_N)
#define CM_vfwcvt       CM_CAT_(__riscv_vfwcvt_f_f_v_f64m, CM_D)
#define CM_vfncvt       CM_CAT_(__riscv_vfncvt_f_f_w_f32m, CM_N)

/* f64 group (LMUL = CM_D = 2*CM_N) */
#define CM_F64V   CM_CAT_(CM_CAT_(vfloat64m, CM_D), _t)
#define CM_I64V   CM_CAT_(CM_CAT_(vint64m, CM_D), _t)
#define CM_U64V   CM_CAT_(CM_CAT_(vuint64m, CM_D), _t)
#define CM_BV     CM_CAT_(CM_CAT_(vbool, CM_BITS), _t)
#define CM_vfmv64       CM_CAT_(__riscv_vfmv_v_f_f64m, CM_D)
#define CM_vfabs64      CM_CAT_(__riscv_vfabs_v_f64m, CM_D)
#define CM_vfadd64      CM_CAT_(__riscv_vfadd_vv_f64m, CM_D)
#define CM_vfsub64      CM_CAT_(__riscv_vfsub_vv_f64m, CM_D)
#define CM_vfmul64      CM_CAT_(__riscv_vfmul_vv_f64m, CM_D)
#define CM_vfmul64f     CM_CAT_(__riscv_vfmul_vf_f64m, CM_D)
#define CM_vfmacc64f    CM_CAT_(__riscv_vfmacc_vf_f64m, CM_D)
#define CM_vfmacc64v    CM_CAT_(__riscv_vfmacc_vv_f64m, CM_D)
#define CM_vfnmsac64v   CM_CAT_(__riscv_vfnmsac_vv_f64m, CM_D)
#define CM_vmvcopy64    CM_CAT_(__riscv_vmv_v_v_f64m, CM_D)
#define CM_vmerge64     CM_CAT_(__riscv_vmerge_vvm_f64m, CM_D)
#define CM_vluxei64     CM_CAT_(__riscv_vluxei64_v_f64m, CM_D)
#define CM_vfrtz64      CM_CAT_(__riscv_vfcvt_rtz_x_f_v_i64m, CM_D)
#define CM_vfi64f64     CM_CAT_(__riscv_vfcvt_f_x_v_f64m, CM_D)
#define CM_vmergei64    CM_CAT_(__riscv_vmerge_vvm_i64m, CM_D)
#define CM_vaddi64mu    CM_CAT_(CM_CAT_(__riscv_vadd_vx_i64m, CM_D), _mu)
#define CM_vfsub64fmu   CM_CAT_(CM_CAT_(__riscv_vfsub_vf_f64m, CM_D), _mu)
#define CM_vfadd64fmu   CM_CAT_(CM_CAT_(__riscv_vfadd_vf_f64m, CM_D), _mu)
#define CM_vand64       CM_CAT_(__riscv_vand_vx_i64m, CM_D)
#define CM_vandu64      CM_CAT_(__riscv_vand_vx_u64m, CM_D)
#define CM_vaddu64      CM_CAT_(__riscv_vadd_vx_u64m, CM_D)
#define CM_vsllu64      CM_CAT_(__riscv_vsll_vx_u64m, CM_D)
#define CM_vreint_i2u   CM_CAT_(CM_CAT_(__riscv_vreinterpret_v_i64m, CM_D), CM_CAT_(_u64m, CM_D))

/* mask ops (mask LMUL suffix is shared by f32mN and f64m2N) */
#define CM_vmnot   CM_CAT_(__riscv_vmnot_m_b, CM_BITS)
#define CM_vmand   CM_CAT_(__riscv_vmand_mm_b, CM_BITS)
#define CM_vmor    CM_CAT_(__riscv_vmor_mm_b, CM_BITS)
#define CM_vcpop   CM_CAT_(__riscv_vcpop_m_b, CM_BITS)
#define CM_BMASK(name)    CM_CAT_(CM_CAT_(name, CM_D), CM_CAT_(_b, CM_BITS))
#define CM_vmflt64f CM_BMASK(__riscv_vmflt_vf_f64m)
#define CM_vmfgt64f CM_BMASK(__riscv_vmfgt_vf_f64m)
#define CM_vmfeq64f CM_BMASK(__riscv_vmfeq_vf_f64m)
#define CM_vmfne64v CM_BMASK(__riscv_vmfne_vv_f64m)

/* z = idh - roundeven(idh); *q = roundeven(idh) as int64.
   The reference uses frintn / __builtin_roundeven, i.e. round-to-nearest with
   ties to even independently of the dynamic rounding mode.  RVV has no
   frint/froundeven, and vfcvt.x.f.v follows frm, so the tie-to-even rounding is
   rebuilt from an RTZ conversion (mode independent) plus a tie fix-up: the
   fractional part d = idh - trunc(idh) is exact and |d| < 1, so |d| > 1/2 means
   away-from-zero rounding, |d| == 1/2 needs ties-to-even. */
static inline CM_F64V
cm_roundeven_diff (CM_F64V idh, CM_I64V *q, size_t vl)
{
  CM_I64V t  = CM_vfrtz64 (idh, vl);
  CM_F64V tf = CM_vfi64f64 (t, vl);
  CM_F64V d  = CM_vfsub64 (idh, tf, vl);
  CM_BV odd  = CM_BMASK(__riscv_vmseq_vx_i64m)(CM_vand64 (t, 1, vl), 1, vl);
  CM_BV up   = CM_vmor (CM_vmfgt64f (d, 0.5, vl),
                        CM_vmand (CM_vmfeq64f (d, 0.5, vl), odd, vl), vl);
  CM_BV dn   = CM_vmor (CM_vmflt64f (d, -0.5, vl),
                        CM_vmand (CM_vmfeq64f (d, -0.5, vl), odd, vl), vl);
  /* id = trunc + (up ? 1 : 0) - (dn ? 1 : 0); z = d - (up ? 1 : 0) + (dn ? 1 : 0).
     The merge operand of the masked adds carries the lanes that are not
     rounded away from zero, so no extra splat constants are needed. */
  CM_I64V ia = CM_vaddi64mu (up, t, t, 1, vl);
  ia = CM_vaddi64mu (dn, ia, ia, -1, vl);
  CM_F64V z = CM_vfsub64fmu (up, d, d, 1.0, vl);
  z = CM_vfadd64fmu (dn, z, z, 1.0, vl);
  *q = ia;
  return z;
}

/* Vectorized fast path for the |x| in [2^-11, 2^26] classes.
   `x` is the raw f32 argument group, `vl` its lane count (== vsetvlmax of
   CM_N).  This is the *hot* half of the opt-03 split: out of line and free of
   any call, so the ABI entry can reach it with a tail call and needs no
   callee-saved vector state.  Lanes with |x| < 2^-11 are produced exactly as
   the reference does, but are evaluated outside the f64 arithmetic; the
   |x| > 2^26 / Inf / NaN lanes are zeroed here and repaired by cm_cosf_cold(). */
static __attribute__((noinline)) CM_F32V
cm_cosf_hot (CM_F32V x, size_t vl)
{
  /* ---- widening (float -> double); reference computes in double ---- */
  CM_F64V xd = CM_vfwcvt (x, vl);

  /* ---- argument classification (reference works on ax = bits<<1) ---- */
  CM_F64V axd  = CM_vfabs64 (xd, vl);
  CM_BV m_nan  = CM_vmfne64v (xd, xd, vl);
  CM_BV m_tiny = CM_vmflt64f (axd, 0x1p-11, vl);        /* ax <  0x74000000 */
  CM_BV m_big  = CM_vmor (CM_vmfgt64f (axd, 0x1p26, vl),/* ax >  0x99000000 */
                          m_nan, vl);
  CM_BV m_small = CM_vmflt64f (axd, 0x1.a41896p+3, vl); /* ax <  0x82a41896 */
  CM_BV m_special = CM_vmfeq64f (axd, 0x1.2d97c8p+2, vl); /* == 0x812d97c8 */
  CM_BV m_fast = CM_vmnot (CM_vmor (m_tiny, m_big, vl), vl);

  /* Lanes that are not on the vectorized path are replaced by zero before any
     f64 arithmetic: the huge/NaN lanes would otherwise raise spurious invalid
     or overflow flags (vfcvt on |x| ~ 1e38 saturates and signals NV). */
  CM_F64V zero64 = CM_vfmv64 (0.0, vl);
  xd = CM_vmerge64 (zero64, xd, m_fast, vl);

  /* ---- range reduction by pi/16, both reference variants ---- */
  CM_F64V idh_s = CM_vfmul64f (xd, 0x1.45f306dc9c883p+2, vl); /* rltl0 */
  CM_F64V idh_f = CM_vfmul64f (xd, 0x1.45f306ep+2, vl);       /* rltl  */
  CM_F64V idl   = CM_vfmul64f (xd, -0x1.b1bbead603d8bp-29, vl);
  CM_I64V ia_s, ia_f;
  CM_F64V z_s = cm_roundeven_diff (idh_s, &ia_s, vl);
  CM_F64V z_f = CM_vfadd64 (cm_roundeven_diff (idh_f, &ia_f, vl), idl, vl);
  CM_F64V z  = CM_vmerge64 (z_f, z_s, m_small, vl);  /* small lanes take z_s */
  CM_I64V ia = CM_vmergei64 (ia_f, ia_s, m_small, vl);

  /* ---- table lookup: c0 = cos(ia*pi/16), s0 = sin(ia*pi/16) ---- */
  CM_U64V iau = CM_vreint_i2u (ia);   /* pure bit reinterpretation, no vl */
  CM_U64V ic  = CM_vsllu64 (CM_vandu64 (iau, 31, vl), 3, vl);
  CM_U64V is  = CM_vsllu64 (CM_vandu64 (CM_vaddu64 (iau, 8, vl), 31, vl), 3, vl);
  CM_F64V c0  = CM_vluxei64 (core_math_cosf_tb, ic, vl);
  CM_F64V s0  = CM_vluxei64 (core_math_cosf_tb, is, vl);

  /* ---- polynomial in the reduced argument ---- */
  CM_F64V z2 = CM_vfmul64 (z, z, vl);
  CM_F64V z4 = CM_vfmul64 (z2, z2, vl);
  /* opt-02: the three mul+add pairs of each polynomial are fused into
     vfmacc, so the product is exact before the single rounding and the
     association of the reference is preserved:
       aa = (ba0 + z2*ba1) + z4*(ba2 + z2*ba3).  */
  CM_F64V aa = CM_vfmacc64v (CM_vfmacc64f (CM_vfmv64 (core_math_cosf_ba[0], vl), core_math_cosf_ba[1], z2, vl),
                             z4, CM_vfmacc64f (CM_vfmv64 (core_math_cosf_ba[2], vl), core_math_cosf_ba[3], z2, vl), vl);
  CM_F64V bb = CM_vfmacc64v (CM_vfmacc64f (CM_vfmv64 (core_math_cosf_bb[0], vl), core_math_cosf_bb[1], z2, vl),
                             z4, CM_vfmacc64f (CM_vfmv64 (core_math_cosf_bb[2], vl), core_math_cosf_bb[3], z2, vl), vl);

  /* rltl0 class: r = c0 + aa*(z*s0) - bb*(z2*c0)          (|x| < 0x1.a41896p+3)
     opt-02: the two trailing mul+add pairs are fused into vfmacc/vfnmsac;
     c0 is read twice, so the accumulator starts from a register copy.  */
  CM_F64V zc0  = CM_vfmul64 (z, c0, vl);
  CM_F64V z2c0 = CM_vfmul64 (z2, c0, vl);
  CM_F64V rs = CM_vfmacc64v (CM_vmvcopy64 (c0, vl), CM_vfmul64 (z, s0, vl), aa, vl);
  rs = CM_vfnmsac64v (rs, bb, z2c0, vl);
  /* rltl class:  r = c0 + z*(aa*s0 - bb*(z*c0))           (up to 2^26) */
  CM_F64V rb = CM_vfmacc64v (CM_vmvcopy64 (c0, vl), z,
                             CM_vfnmsac64v (CM_vfmul64 (aa, s0, vl), bb, zc0, vl), vl);
  CM_F64V r = CM_vmerge64 (rb, rs, m_small, vl);

  /* reference as_cosf_database(x, 0.0) for the single small-path hard case:
     0x1.99bc5cp-27 + (-0x1p-52) is exact in double and is what the scalar
     table returns; it is converted to float together with the whole group. */
  r = CM_vmerge64 (r, CM_vfmv64 (0x1.99bc5cp-27 + (-0x1p-52), vl), m_special, vl);

  CM_F32V y = CM_vfncvt (r, vl);

  /* ---- |x| < 2^-11: 0.5f * fmaf(x, -x, 2.0f) ---- */
  CM_F32V two  = CM_vfmv32 (2.0f, vl);
  CM_F32V negx = CM_vfneg32 (x, vl);
  /* masked so that the f32 product cannot overflow on the huge lanes (that
     would raise a spurious overflow/inexact even though the lane is replaced) */
  CM_F32V yt = CM_vfmacc32m (m_tiny, two, x, negx, vl);
  yt = CM_vfmul32f (yt, 0.5f, vl);
  y = CM_vmerge32 (y, yt, m_tiny, vl);

  return y;
}

/* Cold lanes of the opt-03 split: |x| > 2^26, Inf and NaN.  Out of line and
   call-free-lane-wise, exactly the reference's per-lane scalar path; it is the
   only place that needs a stack buffer, which is why it must not live on the
   hot path. */
static __attribute__((noinline)) CM_F32V
cm_cosf_cold (CM_F32V x, size_t vl)
{
  CM_F32V y = cm_cosf_hot (x, vl);
  /* VLA scratch: only this rare path touches memory, and the lane count is
     vl (= VLMAX of the group), so no fixed lane bound is assumed. */
  float xbuf[vl], ybuf[vl];
  CM_vse32 (xbuf, x, vl);
  CM_vse32 (ybuf, y, vl);
  for (size_t i = 0; i < vl; i++) {
    cm_b32u32_u bi = {.f = xbuf[i]};
    if ((bi.u << 1) > 0x99000000u)   /* reference cr_cosf() dispatch */
      ybuf[i] = cm_as_cosf_big (xbuf[i]);
  }
  return CM_vle32 (ybuf, vl);
}

/* ABI-facing dispatcher (opt-03).  It classifies in the f32 domain, so the
   entry never widens, never touches memory and never spills: both branches are
   tail calls that hand the argument group straight to an out-of-line body. */
static inline CM_F32V
cm_cosf_body (CM_F32V x, size_t vl)
{
  CM_F32V ax = CM_vfabs32 (x, vl);
  CM_BV m_cold = CM_vmor (CM_vmfgt32f (ax, 0x1p26f, vl),
                          CM_vmfne32v (x, x, vl), vl);
  if (CM_vcpop (m_cold, vl) != 0)
    return cm_cosf_cold (x, vl);
  return cm_cosf_hot (x, vl);
}

__attribute__((noinline, noclone, riscv_vector_cc))
vfloat32m8_t
_ZGV8Nxv_cosf (vfloat32m8_t x)
{
  const size_t vl8 = __riscv_vsetvlmax_e32m8 ();
  const size_t vlm = vl8 / 2;   /* lanes of one f32m4/f64m8 half */

  vfloat32m4_t lo = __riscv_vlmul_trunc_v_f32m8_f32m4 (x);
  vfloat32m4_t hi = __riscv_vlmul_trunc_v_f32m8_f32m4 (
      __riscv_vslidedown_vx_f32m8 (x, vlm, vl8));

  vfloat32m4_t ylo = cm_cosf_body (lo, vlm);
  vfloat32m4_t yhi = cm_cosf_body (hi, vlm);

  /* lanes [0, vlm) already hold ylo; vslideup writes yhi into [vlm, vl8) */
  vfloat32m8_t y = __riscv_vlmul_ext_v_f32m4_f32m8 (ylo);
  return __riscv_vslideup_vx_f32m8 (y, __riscv_vlmul_ext_v_f32m4_f32m8 (yhi),
                                    vlm, vl8);
}
