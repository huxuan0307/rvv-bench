/* SPDX-License-Identifier: BSL-1.0 */
/* Copyright (C) 2010-2025 Naoki Shibata and contributors */
/* Derived from SLEEF src/libm/sleefsimdsp.c (xcosf) @ 7623d6cfa2712462880fa63a4d0f0b5f775d1a83 */
/* Full license text: see ../LICENSES.md */

/* sleef_3.5ulp cosf, LMUL2 VLA-nomask cell: the complete implementation of this
   grid in one translation unit.  Provenance, algorithm notes and the source's
   constant-table declaration live in ../header/sleef_3.5ulp.h.

   Per-cell choices (each one is the variant the delivered build used):
     - the two cold tiers (|x| >= 125 and the Payne-Hanek |x| >= 39000 tier)
       are out of line, so the hot |x| < 125 body stays a straight-line leaf;
       the call is taken only when some lane is outside the fast range.
     - the quadrant estimate keeps the two-instruction form (vmul, vsub); the
       fused vfmadd form measured slower on this grid.
     - the polynomial is Estrin (dependency depth 2 instead of 4 for the same
       four multiplies).
     - the conditional negation keeps the mask form (vand + vmseq + vfneg +
       vmerge); the sign-injection rewrite measured 2.47% slower here.

   Rounding mode: the only mode-sensitive instruction in the body is the float
   to integer conversion of the quadrant count (vfcvt.x.f.v with the dynamic
   rounding mode).  RVV has no static round-to-nearest-even encoding for it, so
   sleef_cosf_core_vf writes the frm CSR around the body, and only when the
   caller's frm is not already RNE. */

#include <riscv_vector.h>
#include <stddef.h>
#include <stdint.h>

#include "../header/sleef_3.5ulp.h"

/* ------------------------------------------------------------------------- *
 * Types: one entry translation unit == one LMUL == one register group size.
 * Intrinsic names are spelled out per cell; nothing here is selected at
 * compile time.
 * ------------------------------------------------------------------------- */

typedef vfloat32m2_t SLEEF_VF;
typedef vint32m2_t SLEEF_VI;
typedef vuint32m2_t SLEEF_VU;
typedef vbool16_t sleef_vopmask;

/* ------------------------------------------------------------------------- *
 * Constants: verbatim from SLEEF src/common/misc.h.
 * ------------------------------------------------------------------------- */

#define SLEEF_M_1_PI 0.318309886183790671537767526745028724

#define SLEEF_PI_Af 3.140625f
#define SLEEF_PI_Bf 0.0009670257568359375f
#define SLEEF_PI_Cf 6.2771141529083251953e-07f
#define SLEEF_PI_Df 1.2154201256553420762e-10f
#define SLEEF_TRIGRANGEMAXf 39000

#define SLEEF_PI_A2f 3.1414794921875f
#define SLEEF_PI_B2f 0.00011315941810607910156f
#define SLEEF_PI_C2f 1.9841872589410058936e-09f
#define SLEEF_TRIGRANGEMAX2f 125.0f

/* ------------------------------------------------------------------------- *
 * SLEEF helper -> RVV intrinsic mapping (single precision, this cell's LMUL).
 * Names keep the upstream helper suffix so this file can be read against
 * src/arch/helperrvv.h and src/common/df.h line by line.
 * ------------------------------------------------------------------------- */

/* vadd_vf_vf_vf */
static inline SLEEF_VF sl_vadd_vf_vf_vf(SLEEF_VF x, SLEEF_VF y, size_t vl) {
  return __riscv_vfadd(x, y, vl);
}
/* vsub_vf_vf_vf */
static inline SLEEF_VF sl_vsub_vf_vf_vf(SLEEF_VF x, SLEEF_VF y, size_t vl) {
  return __riscv_vfsub(x, y, vl);
}
/* vmul_vf_vf_vf */
static inline SLEEF_VF sl_vmul_vf_vf_vf(SLEEF_VF x, SLEEF_VF y, size_t vl) {
  return __riscv_vfmul(x, y, vl);
}
/* vmla_vf_vf_vf_vf == z + x*y.  Upstream builds the RVV backend with
   ENABLE_FMA_SP, so vmla is a fused multiply-add (helperrvv.h). */
static inline SLEEF_VF sl_vmla_vf_vf_vf_vf(SLEEF_VF x, SLEEF_VF y, SLEEF_VF z, size_t vl) {
  return __riscv_vfmadd(x, y, z, vl);
}
/* vfma_vf_vf_vf_vf == x*y + z */
static inline SLEEF_VF sl_vfma_vf_vf_vf_vf(SLEEF_VF x, SLEEF_VF y, SLEEF_VF z, size_t vl) {
  return __riscv_vfmadd(x, y, z, vl);
}
/* vfmapn_vf_vf_vf_vf == x*y - z */
static inline SLEEF_VF sl_vfmapn_vf_vf_vf_vf(SLEEF_VF x, SLEEF_VF y, SLEEF_VF z, size_t vl) {
  return __riscv_vfmsub(x, y, z, vl);
}
/* vneg_vf_vf */
static inline SLEEF_VF sl_vneg_vf_vf(SLEEF_VF x, size_t vl) {
  return __riscv_vfneg(x, vl);
}
/* vabs_vf_vf */
static inline SLEEF_VF sl_vabs_vf_vf(SLEEF_VF x, size_t vl) {
  return __riscv_vfabs(x, vl);
}
/* vmulsign_vf_vf_vf */
static inline SLEEF_VF sl_vmulsign_vf_vf_vf(SLEEF_VF x, SLEEF_VF y, size_t vl) {
  return __riscv_vfsgnjx(x, y, vl);
}
/* vorsign_vf_vf_vf: x with sign bit = sign(x) | sign(y), as upstream
   helperrvv.h implements it for the RVV backend. */
static inline SLEEF_VF sl_vorsign_vf_vf_vf(SLEEF_VF x, SLEEF_VF y, size_t vl) {
  SLEEF_VI xi = __riscv_vreinterpret_v_f32m2_i32m2(x);
  SLEEF_VI yi = __riscv_vreinterpret_v_f32m2_i32m2(y);
  return __riscv_vfsgnj(x, __riscv_vreinterpret_v_i32m2_f32m2(__riscv_vor(xi, yi, vl)), vl);
}
/* (float)x with round-to-nearest-even, independent of the caller's frm.
   With -frounding-math -ftrapping-math GCC may not fold the narrowing
   conversion of the double 1/pi constant into a static float literal, so the
   conversion is emitted as a runtime `fcvt.s.d` that would otherwise obey
   whatever frm the caller left behind.  The scalar conversion does carry an
   immediate rounding mode, so pin it to RNE here: bit-identical to the
   RNE-converted constant, and no frm access. */
static inline float sl_f32_rne(double x) {
  float r;
  asm("fcvt.s.d %0,%1,rne" : "=f"(r) : "f"(x));
  return r;
}
/* vcast_vf_f */
static inline SLEEF_VF sl_vcast_vf_f(float f, size_t vl) {
  return __riscv_vfmv_v_f_f32m2(f, vl);
}
/* vcast_vi2_i */
static inline SLEEF_VI sl_vcast_vi2_i(int i, size_t vl) {
  return __riscv_vmv_v_x_i32m2(i, vl);
}
/* vcast_vf_vi2 */
static inline SLEEF_VF sl_vcast_vf_vi2(SLEEF_VI i, size_t vl) {
  return __riscv_vfcvt_f(i, vl);
}
/* vrint_vi2_vf: round-to-nearest-even, the mode SLEEF pins for its kernels.
   Dynamic rounding form; sleef_cosf_core_vf guarantees frm == RNE around the
   body, so no frm access is emitted here. */
static inline SLEEF_VI sl_vrint_vi2_vf(SLEEF_VF d, size_t vl) {
  return __riscv_vfcvt_x_f_v_i32m2(d, vl);
}
/* vtruncate_vi2_vf */
static inline SLEEF_VI sl_vtruncate_vi2_vf(SLEEF_VF d, size_t vl) {
  return __riscv_vfcvt_rtz_x(d, vl);
}
/* all-bits-set float: upstream builds it by OR-ing -1 into the bit pattern
   (vor_vm_vo32_vm with vcast_vi2_i(-1)); same 0xffffffff payload here. */
static inline SLEEF_VF sl_vnanbits_vf(size_t vl) {
  return __riscv_vreinterpret_v_i32m2_f32m2(__riscv_vmv_v_x_i32m2(-1, vl));
}

/* vadd_vi2_vi2_vi2 */
static inline SLEEF_VI sl_vadd_vi2_vi2_vi2(SLEEF_VI x, SLEEF_VI y, size_t vl) {
  return __riscv_vadd(x, y, vl);
}
/* vsub_vi2_vi2_vi2 */
static inline SLEEF_VI sl_vsub_vi2_vi2_vi2(SLEEF_VI x, SLEEF_VI y, size_t vl) {
  return __riscv_vsub(x, y, vl);
}
/* vand_vi2_vi2_vi2 */
static inline SLEEF_VI sl_vand_vi2_vi2_vi2(SLEEF_VI x, SLEEF_VI y, size_t vl) {
  return __riscv_vand(x, y, vl);
}
/* vandnot_vi2_vi2_vi2: (~x) & y */
static inline SLEEF_VI sl_vandnot_vi2_vi2_vi2(SLEEF_VI x, SLEEF_VI y, size_t vl) {
  return __riscv_vand(__riscv_vnot(x, vl), y, vl);
}
/* vsll_vi2_vi2_i */
static inline SLEEF_VI sl_vsll_vi2_vi2_i(SLEEF_VI x, int c, size_t vl) {
  return __riscv_vsll(x, c, vl);
}
/* vsra_vi2_vi2_i */
static inline SLEEF_VI sl_vsra_vi2_vi2_i(SLEEF_VI x, int c, size_t vl) {
  return __riscv_vsra(x, c, vl);
}
/* vsrl_vi2_vi2_i (upstream shifts the unsigned reinterpretation) */
static inline SLEEF_VI sl_vsrl_vi2_vi2_i(SLEEF_VI x, int c, size_t vl) {
  return __riscv_vreinterpret_v_u32m2_i32m2(
      __riscv_vsrl_vx_u32m2(__riscv_vreinterpret_v_i32m2_u32m2(x), c, vl));
}

/* vlt_vo_vf_vf */
static inline sleef_vopmask sl_vlt_vo_vf_vf(SLEEF_VF x, SLEEF_VF y, size_t vl) {
  return __riscv_vmflt(x, y, vl);
}
/* vgt_vo_vf_vf */
static inline sleef_vopmask sl_vgt_vo_vf_vf(SLEEF_VF x, SLEEF_VF y, size_t vl) {
  return __riscv_vmfgt(x, y, vl);
}
/* visinf_vo_vf */
static inline sleef_vopmask sl_visinf_vo_vf(SLEEF_VF d, size_t vl) {
  return __riscv_vmfeq(__riscv_vfabs(d, vl), sl_vcast_vf_f(__builtin_inff(), vl), vl);
}
/* visnan_vo_vf */
static inline sleef_vopmask sl_visnan_vo_vf(SLEEF_VF d, size_t vl) {
  return __riscv_vmfne(d, d, vl);
}
/* vgt_vo_vi2_vi2 */
static inline sleef_vopmask sl_vgt_vo_vi2_vi2(SLEEF_VI x, SLEEF_VI y, size_t vl) {
  return __riscv_vmsgt(x, y, vl);
}
/* veq_vo_vi2_vi2 */
static inline sleef_vopmask sl_veq_vo_vi2_vi2(SLEEF_VI x, SLEEF_VI y, size_t vl) {
  return __riscv_vmseq(x, y, vl);
}
/* vor_vo_vo_vo */
static inline sleef_vopmask sl_vor_vo_vo_vo(sleef_vopmask x, sleef_vopmask y, size_t vl) {
  return __riscv_vmor(x, y, vl);
}
/* vtestallones_i_vo32 */
static inline int sl_vtestallones_i_vo32(sleef_vopmask g, size_t vl) {
  return (int)__riscv_vcpop(g, vl) == (int)vl;
}
/* vsel_vf_vo_vf_vf */
static inline SLEEF_VF sl_vsel_vf_vo_vf_vf(sleef_vopmask m, SLEEF_VF x, SLEEF_VF y, size_t vl) {
  return __riscv_vmerge(y, x, m, vl);
}
/* vsel_vi2_vo_vi2_vi2 */
static inline SLEEF_VI sl_vsel_vi2_vo_vi2_vi2(sleef_vopmask m, SLEEF_VI x, SLEEF_VI y, size_t vl) {
  return __riscv_vmerge(y, x, m, vl);
}
/* vand_vi2_vo_vi2 */
static inline SLEEF_VI sl_vand_vi2_vo_vi2(sleef_vopmask m, SLEEF_VI y, size_t vl) {
  return __riscv_vmerge(sl_vcast_vi2_i(0, vl), y, m, vl);
}

/* ------------------------------------------------------------------------- *
 * Double-float ("df") pair helpers: hi + lo carried in two ordinary vectors.
 * Formulas are the ENABLE_FMA_SP arm of SLEEF src/common/df.h, with
 *   vf2getx -> hi, vf2gety -> lo, vfma -> vfmadd, vfmapn -> vfmsub.
 * ------------------------------------------------------------------------- */

/* dfmul_vf2_vf_vf */
static inline void sl_dfmul_vf2_vf_vf(SLEEF_VF x, SLEEF_VF y, size_t vl,
                                      SLEEF_VF *oh, SLEEF_VF *ol) {
  SLEEF_VF s = sl_vmul_vf_vf_vf(x, y, vl);
  *oh = s;
  *ol = sl_vfmapn_vf_vf_vf_vf(x, y, s, vl);
}
/* dfmul_vf2_vf2_vf */
static inline void sl_dfmul_vf2_vf2_vf(SLEEF_VF xh, SLEEF_VF xl, SLEEF_VF y, size_t vl,
                                       SLEEF_VF *oh, SLEEF_VF *ol) {
  SLEEF_VF s = sl_vmul_vf_vf_vf(xh, y, vl);
  *oh = s;
  *ol = sl_vfma_vf_vf_vf_vf(xl, y, sl_vfmapn_vf_vf_vf_vf(xh, y, s, vl), vl);
}
/* dfmul_vf2_vf2_vf2 */
static inline void sl_dfmul_vf2_vf2_vf2(SLEEF_VF xh, SLEEF_VF xl,
                                        SLEEF_VF yh, SLEEF_VF yl,
                                        size_t vl, SLEEF_VF *oh, SLEEF_VF *ol) {
  SLEEF_VF s = sl_vmul_vf_vf_vf(xh, yh, vl);
  SLEEF_VF t = sl_vfmapn_vf_vf_vf_vf(xh, yh, s, vl);
  t = sl_vfma_vf_vf_vf_vf(xl, yh, t, vl);
  t = sl_vfma_vf_vf_vf_vf(xh, yl, t, vl);
  *oh = s;
  *ol = t;
}
/* dfadd2_vf2_vf2_vf2 */
static inline void sl_dfadd2_vf2_vf2_vf2(SLEEF_VF xh, SLEEF_VF xl,
                                         SLEEF_VF yh, SLEEF_VF yl,
                                         size_t vl, SLEEF_VF *oh, SLEEF_VF *ol) {
  SLEEF_VF s = sl_vadd_vf_vf_vf(xh, yh, vl);
  SLEEF_VF v = sl_vsub_vf_vf_vf(s, xh, vl);
  SLEEF_VF t = sl_vadd_vf_vf_vf(sl_vsub_vf_vf_vf(xh, sl_vsub_vf_vf_vf(s, v, vl), vl),
                                sl_vsub_vf_vf_vf(yh, v, vl), vl);
  *oh = s;
  *ol = sl_vadd_vf_vf_vf(t, sl_vadd_vf_vf_vf(xl, yl, vl), vl);
}
/* dfnormalize_vf2_vf2 */
static inline void sl_dfnormalize_vf2_vf2(SLEEF_VF th, SLEEF_VF tl, size_t vl,
                                          SLEEF_VF *oh, SLEEF_VF *ol) {
  SLEEF_VF s = sl_vadd_vf_vf_vf(th, tl, vl);
  *oh = s;
  *ol = sl_vadd_vf_vf_vf(sl_vsub_vf_vf_vf(th, s, vl), tl, vl);
}

/* ------------------------------------------------------------------------- *
 * Range reduction helpers, transcribed from SLEEF src/libm/sleefsimdsp.c.
 * ------------------------------------------------------------------------- */

/* vilogb2k_vi2_vf: unbiased exponent of a finite non-zero float. */
static inline SLEEF_VI sl_vilogb2k_vi2_vf(SLEEF_VF d, size_t vl) {
  SLEEF_VI q = sl_vsrl_vi2_vi2_i(__riscv_vreinterpret_v_f32m2_i32m2(d), 23, vl);
  q = sl_vand_vi2_vi2_vi2(q, sl_vcast_vi2_i(0xff, vl), vl);
  return sl_vsub_vi2_vi2_vi2(q, sl_vcast_vi2_i(0x7f, vl), vl);
}

/* vldexp3_vf_vf_vi2: multiply by 2^q, exponent-add form (no range guard,
   exactly as upstream; reachable only for the rempi path on large |x|). */
static inline SLEEF_VF sl_vldexp3_vf_vf_vi2(SLEEF_VF d, SLEEF_VI q, size_t vl) {
  SLEEF_VI bits = sl_vadd_vi2_vi2_vi2(
      __riscv_vreinterpret_v_f32m2_i32m2(d), sl_vsll_vi2_vi2_i(q, 23, vl), vl);
  return __riscv_vreinterpret_v_i32m2_f32m2(bits);
}

/* rempisubf: split x into (integer-ish part, residual).  Non-FULL_FP_ROUNDING
   arm, i.e. the arm upstream uses for its default builds. */
static inline void sl_rempisubf(SLEEF_VF x, size_t vl, SLEEF_VF *od, SLEEF_VI *oi) {
  SLEEF_VF c = sl_vmulsign_vf_vf_vf(sl_vcast_vf_f((float)(1 << 23), vl), x, vl);
  SLEEF_VF four_x = sl_vmul_vf_vf_vf(sl_vcast_vf_f(4.0f, vl), x, vl);
  SLEEF_VF rint4x = sl_vsel_vf_vo_vf_vf(
      sl_vgt_vo_vf_vf(sl_vabs_vf_vf(four_x, vl), sl_vcast_vf_f((float)(1 << 23), vl), vl),
      four_x,
      sl_vorsign_vf_vf_vf(sl_vsub_vf_vf_vf(sl_vmla_vf_vf_vf_vf(sl_vcast_vf_f(4.0f, vl), x, c, vl), c, vl), x, vl),
      vl);
  SLEEF_VF rintx = sl_vsel_vf_vo_vf_vf(
      sl_vgt_vo_vf_vf(sl_vabs_vf_vf(x, vl), sl_vcast_vf_f((float)(1 << 23), vl), vl),
      x,
      sl_vorsign_vf_vf_vf(sl_vsub_vf_vf_vf(sl_vadd_vf_vf_vf(x, c, vl), c, vl), x, vl),
      vl);
  *od = sl_vmla_vf_vf_vf_vf(sl_vcast_vf_f(-0.25f, vl), rint4x, x, vl);
  *oi = sl_vtruncate_vi2_vf(
      sl_vmla_vf_vf_vf_vf(sl_vcast_vf_f(-4.0f, vl), rintx, rint4x, vl), vl);
}

/* vgather_vf_p_vi2: table gather, byte-indexed (upstream scales the signed
   index by sizeof(float)). */
static inline SLEEF_VF sl_vgather_vf_p_vi2(const float *tab, SLEEF_VI vi, size_t vl) {
  SLEEF_VU idx = __riscv_vreinterpret_v_i32m2_u32m2(vi);
  return __riscv_vluxei32(tab, __riscv_vmul(idx, sizeof(float), vl), vl);
}

/* rempif: Payne-Hanek style reduction by pi for the huge-argument tier.
   Returns the reduced |argument| as a df pair plus the quadrant count, the
   same triple upstream packs into dfi_t. */
static inline void sl_rempif(SLEEF_VF a, size_t vl,
                             SLEEF_VF *odh, SLEEF_VF *odl, SLEEF_VI *oi) {
  SLEEF_VF xh, xl, yh, yl;
  SLEEF_VI ex = sl_vilogb2k_vi2_vf(a, vl);

  ex = sl_vsub_vi2_vi2_vi2(ex, sl_vcast_vi2_i(25, vl), vl);
  SLEEF_VI q = sl_vand_vi2_vo_vi2(sl_vgt_vo_vi2_vi2(ex, sl_vcast_vi2_i(90 - 25, vl), vl),
                                  sl_vcast_vi2_i(-64, vl), vl);
  a = sl_vldexp3_vf_vf_vi2(a, q, vl);
  ex = sl_vandnot_vi2_vi2_vi2(sl_vsra_vi2_vi2_i(ex, 31, vl), ex, vl);
  ex = sl_vsll_vi2_vi2_i(ex, 2, vl);

  sl_dfmul_vf2_vf_vf(a, sl_vgather_vf_p_vi2(sleef_35ulp_cosf_rempitabsp, ex, vl), vl, &xh, &xl);
  SLEEF_VF rf;
  SLEEF_VI ri;
  sl_rempisubf(xh, vl, &rf, &ri);
  q = ri;
  xh = rf;
  sl_dfnormalize_vf2_vf2(xh, xl, vl, &xh, &xl);

  sl_dfmul_vf2_vf_vf(a, sl_vgather_vf_p_vi2(sleef_35ulp_cosf_rempitabsp + 1, ex, vl), vl, &yh, &yl);
  sl_dfadd2_vf2_vf2_vf2(xh, xl, yh, yl, vl, &xh, &xl);
  sl_rempisubf(xh, vl, &rf, &ri);
  q = sl_vadd_vi2_vi2_vi2(q, ri, vl);
  xh = rf;
  sl_dfnormalize_vf2_vf2(xh, xl, vl, &xh, &xl);

  yh = sl_vgather_vf_p_vi2(sleef_35ulp_cosf_rempitabsp + 2, ex, vl);
  yl = sl_vgather_vf_p_vi2(sleef_35ulp_cosf_rempitabsp + 3, ex, vl);
  {
    SLEEF_VF mh, ml;
    sl_dfmul_vf2_vf2_vf(yh, yl, a, vl, &mh, &ml);
    yh = mh;
    yl = ml;
  }
  sl_dfadd2_vf2_vf2_vf2(xh, xl, yh, yl, vl, &xh, &xl);
  sl_dfnormalize_vf2_vf2(xh, xl, vl, &xh, &xl);

  {
    SLEEF_VF mh, ml;
    sl_dfmul_vf2_vf2_vf2(xh, xl,
                         sl_vcast_vf_f(3.1415927410125732422f * 2.0f, vl),
                         sl_vcast_vf_f(-8.7422776573475857731e-08f * 2.0f, vl),
                         vl, &mh, &ml);
    xh = mh;
    xl = ml;
  }
  /* vsel_vf2_vo_vf2_vf2(vlt(|a| < 0.7), vcast_vf2_vf_vf(a, 0), x) */
  sleef_vopmask o = sl_vlt_vo_vf_vf(sl_vabs_vf_vf(a, vl), sl_vcast_vf_f(0.7f, vl), vl);
  xh = sl_vsel_vf_vo_vf_vf(o, a, xh, vl);
  xl = sl_vsel_vf_vo_vf_vf(o, sl_vcast_vf_f(0.0f, vl), xl, vl);

  *odh = xh;
  *odl = xl;
  *oi = q;
}

/* ------------------------------------------------------------------------- *
 * Kernel: SLEEF xcosf (u35), one VLA pass of VLMAX f32 lanes.
 * ------------------------------------------------------------------------- */

/* always_inline mirrors upstream's INLINE macro (misc.h: SLEEF_ALWAYS_INLINE):
   the entry is one straight-line body, with no intra-object call and no second
   copy of the reduction tiers. */
/* The two cold tiers (|x| >= 125 and the |x| >= 39000 Payne-Hanek tier) live
   out of line, so the hot |x| < 125 body stays a straight-line leaf.  The call
   is taken only when some lane is outside the fast range. */
__attribute__((noinline)) static void sleef_cosf_cold_vf(SLEEF_VF r, SLEEF_VF d,
                                                        SLEEF_VI q, size_t vl,
                                                        SLEEF_VF *od, SLEEF_VI *oq) {
  SLEEF_VF u, s;
  sleef_vopmask g =
      sl_vlt_vo_vf_vf(sl_vabs_vf_vf(r, vl), sl_vcast_vf_f(SLEEF_TRIGRANGEMAX2f, vl), vl);
  /* |x| >= 125: extended reduction by pi/2 with four split constants. */
  s = sl_vcast_vf_vi2(q, vl);
  u = sl_vmla_vf_vf_vf_vf(s, sl_vcast_vf_f(-SLEEF_PI_Af * 0.5f, vl), r, vl);
  u = sl_vmla_vf_vf_vf_vf(s, sl_vcast_vf_f(-SLEEF_PI_Bf * 0.5f, vl), u, vl);
  u = sl_vmla_vf_vf_vf_vf(s, sl_vcast_vf_f(-SLEEF_PI_Cf * 0.5f, vl), u, vl);
  u = sl_vmla_vf_vf_vf_vf(s, sl_vcast_vf_f(-SLEEF_PI_Df * 0.5f, vl), u, vl);

  d = sl_vsel_vf_vo_vf_vf(g, d, u, vl);
  g = sl_vlt_vo_vf_vf(sl_vabs_vf_vf(r, vl), sl_vcast_vf_f((float)SLEEF_TRIGRANGEMAXf, vl), vl);

  if (!sl_vtestallones_i_vo32(g, vl)) {
    /* |x| >= 39000: Payne-Hanek tier. */
    SLEEF_VF dh, dl;
    SLEEF_VI qi;
    sl_rempif(r, vl, &dh, &dl, &qi);

    SLEEF_VI q2 = sl_vand_vi2_vi2_vi2(qi, sl_vcast_vi2_i(3, vl), vl);
    q2 = sl_vadd_vi2_vi2_vi2(
        sl_vadd_vi2_vi2_vi2(q2, q2, vl),
        sl_vsel_vi2_vo_vi2_vi2(sl_vgt_vo_vf_vf(dh, sl_vcast_vf_f(0.0f, vl), vl),
                               sl_vcast_vi2_i(8, vl), sl_vcast_vi2_i(7, vl), vl),
        vl);
    q2 = sl_vsra_vi2_vi2_i(q2, 1, vl);
    sleef_vopmask o = sl_veq_vo_vi2_vi2(
        sl_vand_vi2_vi2_vi2(qi, sl_vcast_vi2_i(1, vl), vl), sl_vcast_vi2_i(0, vl), vl);
    SLEEF_VF y = sl_vsel_vf_vo_vf_vf(
        sl_vgt_vo_vf_vf(dh, sl_vcast_vf_f(0.0f, vl), vl),
        sl_vcast_vf_f(0.0f, vl), sl_vcast_vf_f(-1.0f, vl), vl);
    SLEEF_VF zh = sl_vmulsign_vf_vf_vf(sl_vcast_vf_f(3.1415927410125732422f * -0.5f, vl), y, vl);
    SLEEF_VF zl =
        sl_vmulsign_vf_vf_vf(sl_vcast_vf_f(-8.7422776573475857731e-08f * -0.5f, vl), y, vl);
    SLEEF_VF nh, nl;
    sl_dfadd2_vf2_vf2_vf2(dh, dl, zh, zl, vl, &nh, &nl);
    dh = sl_vsel_vf_vo_vf_vf(o, nh, dh, vl);
    dl = sl_vsel_vf_vo_vf_vf(o, nl, dl, vl);

    u = sl_vadd_vf_vf_vf(dh, dl, vl);
    /* upstream: u = reinterpret(vor_vm_vo32_vm(visinf|visnan, bits(u)))
       i.e. lanes that are inf/nan become 0xffffffff, everything else keeps
       the bits of u.  Same payload, expressed as a select. */
    u = sl_vsel_vf_vo_vf_vf(
        sl_vor_vo_vo_vo(sl_visinf_vo_vf(r, vl), sl_visnan_vo_vf(r, vl), vl),
        sl_vnanbits_vf(vl), u, vl);

    q = sl_vsel_vi2_vo_vi2_vi2(g, q, q2, vl);
    d = sl_vsel_vf_vo_vf_vf(g, d, u, vl);
  }

  *od = d;
  *oq = q;
}

/* The kernel body.  Its only rounding-mode-sensitive instruction is the f->i
   conversion of `q` (sl_vrint_vi2_vf -> vfcvt.x.f.v with the dynamic rounding
   mode); RVV has no static round-to-nearest-even encoding for it (the encoding
   carries rm=DYN, and the only static variant is the separate RTZ opcode), so
   a frm write around it is unavoidable -- but only when the caller's frm is
   not already RNE.  sleef_cosf_core_vf below does exactly that. */
__attribute__((always_inline)) static inline SLEEF_VF sleef_cosf_core_body_vf(SLEEF_VF d, size_t vl) {
  SLEEF_VI q;
  SLEEF_VF u, s, r = d;

  q = sl_vrint_vi2_vf(
      sl_vsub_vf_vf_vf(sl_vmul_vf_vf_vf(d, sl_vcast_vf_f(sl_f32_rne(SLEEF_M_1_PI), vl), vl),
                       sl_vcast_vf_f(0.5f, vl), vl), vl);
  q = sl_vadd_vi2_vi2_vi2(sl_vadd_vi2_vi2_vi2(q, q, vl), sl_vcast_vi2_i(1, vl), vl);
  u = sl_vcast_vf_vi2(q, vl);
  d = sl_vmla_vf_vf_vf_vf(u, sl_vcast_vf_f(-SLEEF_PI_A2f * 0.5f, vl), d, vl);
  d = sl_vmla_vf_vf_vf_vf(u, sl_vcast_vf_f(-SLEEF_PI_B2f * 0.5f, vl), d, vl);
  d = sl_vmla_vf_vf_vf_vf(u, sl_vcast_vf_f(-SLEEF_PI_C2f * 0.5f, vl), d, vl);
  sleef_vopmask g =
      sl_vlt_vo_vf_vf(sl_vabs_vf_vf(r, vl), sl_vcast_vf_f(SLEEF_TRIGRANGEMAX2f, vl), vl);
  if (!sl_vtestallones_i_vo32(g, vl)) {
    sleef_cosf_cold_vf(r, d, q, vl, &d, &q);
  }

  s = sl_vmul_vf_vf_vf(d, d, vl);

  /* upstream xors 0x80000000 into d where (q & 2) == 0, which is exactly a
     conditional negation of the whole lane (sign bit flip). */
  /* Conditional negation (q & 2) == 0 expressed as vand + vmseq + vfneg +
     vmerge. */
  d = sl_vsel_vf_vo_vf_vf(
      sl_veq_vo_vi2_vi2(sl_vand_vi2_vi2_vi2(q, sl_vcast_vi2_i(2, vl), vl),
                        sl_vcast_vi2_i(0, vl), vl),
      sl_vneg_vf_vf(d, vl), d, vl);


  /* Estrin instead of Horner: same four multiplies (one vmul for s^2 plus
     three vfmadd), dependency depth 2 instead of 4. */
  {
    SLEEF_VF s2 = sl_vmul_vf_vf_vf(s, s, vl);
    SLEEF_VF p0 = sl_vmla_vf_vf_vf_vf(
        sl_vcast_vf_f(2.6083159809786593541503e-06f, vl), s,
        sl_vcast_vf_f(-0.0001981069071916863322258f, vl), vl);
    SLEEF_VF p1 = sl_vmla_vf_vf_vf_vf(
        sl_vcast_vf_f(0.00833307858556509017944336f, vl), s,
        sl_vcast_vf_f(-0.166666597127914428710938f, vl), vl);
    u = sl_vmla_vf_vf_vf_vf(p0, s2, p1, vl);
  }

  u = sl_vadd_vf_vf_vf(sl_vmul_vf_vf_vf(s, sl_vmul_vf_vf_vf(u, d, vl), vl), d, vl);

  return u;
}

/* frm conditional write.  Fast path (caller already RNE): one frrm, no write,
   nothing to restore.  Slow path (caller frm != RNE): backup -> set RNE ->
   compute -> restore, so the caller's rounding mode is preserved.  The body
   appears exactly once (both helpers are always_inline), so there is no code
   duplication to regress I-cache. */
__attribute__((always_inline)) static inline SLEEF_VF sleef_cosf_core_vf(SLEEF_VF d, size_t vl) {
  unsigned long frm_in;
  /* frrm is a pure read of the frm CSR; the memory clobber keeps it from
     migrating across the vector work below. */
  asm volatile("frrm %0" : "=r"(frm_in) :: "memory");
  if (frm_in != 0UL) asm volatile("fsrmi zero,0" ::: "memory");
  SLEEF_VF r = sleef_cosf_core_body_vf(d, vl);
  if (frm_in != 0UL) asm volatile("fsrm %0" :: "r"(frm_in) : "memory");
  return r;
}

__attribute__((noinline, noclone, riscv_vector_cc))
SLEEF_VF _ZGV2Nxv_cosf(SLEEF_VF d)
{
    /* VLA no-mask contract: the active length is VLMAX, no length argument. */
    return sleef_cosf_core_vf(d, (size_t)__riscv_vsetvlmax_e32m2());
}
