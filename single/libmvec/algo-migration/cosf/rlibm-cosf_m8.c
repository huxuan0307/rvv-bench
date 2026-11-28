/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2024 Sehyeok Park, Mridul Aanjaneya, and Santosh Nagarakatte, Rutgers Architecture and Programming Languages (RAPL) Group */
/* Derived from The RLIBM Project libm/cosf.c and libm/pi.h, commit a3673fda569a10a86333bf64041aad6fa8d26e96 */
/* Full license text: see ../LICENSES.md */

/* rlibm cosf, LMUL8 VLA-nomask cell: the ABI adapter and the
   algorithm body.  Provenance, algorithm notes and the source's
   constant table declaration are in ../header/rlibm.h (the table itself is
   defined once in ../common/rlibm/rlibm-cosf-tables.c); the licence header
   above is rlibm's own. */

#include <riscv_vector.h>
#include <stdint.h>
#include <stddef.h>

#define RLIBM_CORE rlibm_cosf_core_m8
#define VLMAX_E32 __riscv_vsetvlmax_e32m4

#define FV vfloat32m4_t
#define UV vuint32m4_t
#define BV vbool8_t
#define DV vfloat64m8_t
#define WV vuint64m8_t
#define IV vint64m8_t

#define FT f32m4
#define UT u32m4
#define DT f64m8
#define WT u64m8
#define IT i64m8
#define BT b8

#define FU __riscv_vreinterpret_v_f32m4_u32m4
#define WIDEN_F __riscv_vfwcvt_f_f_v_f64m8
#define NARROW_F __riscv_vfncvt_f_f_w_f32m4
#define WIDEN_U __riscv_vzext_vf2_u64m8
#define RI2D __riscv_vfcvt_f_x_v_f64m8
#define WI __riscv_vreinterpret_v_u64m8_i64m8
#define IU __riscv_vreinterpret_v_i64m8_u64m8
#define GATHER __riscv_vluxei64_v_f64m8_m
#define NAN_DIV __riscv_vfdiv_vv_f32m4_m
#define FMERGE __riscv_vmerge_vvm_f32m4

/* rlibm cosf (binary32) -- RVV vectorisation of the rlibm correctly-rounded
   scalar algorithm.

   Algorithm source
   ----------------
   .dsh/libmvec-ref/rlibm, commit a3673fda569a10a86333bf64041aad6fa8d26e96:
     libm/cosf.c  -- rlibm_cosf() (f32 input, double intermediate result) and
                     the cr_cosf()/cosf() wrappers, which narrow the double
                     result to float with the caller's rounding mode.
     libm/pi.h    -- sinpiMBy256TwoPi[512], the sin(k*pi/256) table, now
                     rlibm_cosf_table (declared in ../header/rlibm.h, defined
                     once in ../common/rlibm/rlibm-cosf-tables.c).
   Authors: Sehyeok Park, Mridul Aanjaneya and Santosh Nagarakatte,
   Rutgers Architecture and Programming Languages (RAPL) Group.
   The source is MIT licensed: the copyright notice is the second line of this
   file and the full text is in ../LICENSES.md.  Nothing in this file is taken
   from a non-permissive source and no system libm is called.

   Scalar algorithm (per lane, x = input bits, b = x << 1 keeps the magnitude
   bits and drops the sign):

     b >= 0xff000000                 -> 0.0f/0.0f (canonical qNaN, INVALID)
     b == 0                          -> 1.0
     b <  0x73000002                 -> 0x1.ffffff8p-1 (double, no arithmetic)
     0x73000002 <= b < 0x78921fb6    -> in-range double polynomial      (small)
     0x78921fb6 <= b < 0x9d000000    -> 2-word (40-bit) reduction        (medium)
     0x9d000000 <= b < 0xff000000    -> 3-word (168-bit) reduction       (large)

   The medium/large reductions turn the significand m (stored with the implicit
   bit) into k = round-to-nearest quadrant index and z = the reduced argument in
   (-0.5, 0.5] * 2^-63 steps, then return

     fma (cospiK, cospiZ, -(sinpiK * sinpiZ)),  sinpiK = T[k & 511],
                                                cospiK = T[(k + 128) & 511]

   with a handful of hard-to-round z values replaced by precomputed constants.
   The scalar source computes in double and narrows once with (float); the
   vector kernel does the same: one vfncvt at the end, so the f32 result is
   bit-identical to cr_cosf() for the rounding mode in frm.

   Vector structure
   ----------------
   * f64 intermediates are the RVV widening type of the f32 LMUL: LMUL1 f32 ->
     f64m2, LMUL2 -> f64m4, LMUL4 -> f64m8.  LMUL8 f32 would need f64m16, which
     RVV does not provide, so this file's core is written on the f32m4 / f64m8
     pair and the entry at the bottom runs it on each half of the input group.
   * All f64 arithmetic is RNE: frm is switched to RNE for the body and restored
     before the narrowing vfncvt, which therefore rounds in the caller's mode --
     exactly the "nearest-even interior, convert to f32 in the target rounding
     mode" contract the rlibm README documents.
   * The two range-reduction columns are pure integer work on 64-bit lane
     vectors.  RVV has no 128-bit lanes, so the multi-word products are formed
     from exact 32x32 partial products plus explicit carry propagation (see
     rlibm_cosf_core_<cell>_large).  Dynamic shifts use vector shift amounts;
     each column variant only supplies in-range amounts, inactive lanes'
     garbage results are discarded by the final merge.
   * Table lookup is a masked vluxei64 gather with byte offsets (8 * index);
     the mask keeps lanes outside the column from touching memory.
   * Hard-to-round points: the scalar source replaces the polynomial result with
     a constant when z equals one of 13 specific doubles.  A per-lane select of
     that constant is exactly equivalent (no arithmetic is skipped that could
     change an observable result), so the vector kernel uses vmfeq.vf/vfmerge
     rather than a scalar fallback.  Values in the other columns are never
     narrowed, so no spurious flags reach the caller.
   * Tiny lanes (|x| < 2^-13) return a constant without any arithmetic in the
     source; their polynomial input is zeroed first so the discarded polynomial
     work cannot raise a spurious inexact/underflow.
   * inf/NaN lanes return 0.0f/0.0f through a masked vfdiv, so INVALID is raised
     on exactly those lanes.
*/

/* ------------------------------------------------------------------ */
/* Token pasting: the f32 / f64 / u64 / mask type suffixes are supplied
   by the FT / UT / DT / WT / IT / BT macros above.                    */
#define RLIBM_CAT_(a, b) a##b
#define RLIBM_CAT(a, b) RLIBM_CAT_(a, b)
#define RLIBM_OP_(a, t) __riscv_##a##_##t
#define RLIBM_OP(a, t) RLIBM_OP_(a, t)
#define RLIBM_OP2_(a, t1, t2) __riscv_##a##_##t1##_##t2
#define RLIBM_OP2(a, t1, t2) RLIBM_OP2_(a, t1, t2)

#define RF(a) RLIBM_OP(a, FT)          /* f32 element width            */
#define RD(a) RLIBM_OP(a, DT)          /* f64 element width            */
#define RU(a) RLIBM_OP(a, UT)          /* u32 element width            */
#define RW(a) RLIBM_OP(a, WT)          /* u64 element width            */
#define RI(a) RLIBM_OP(a, IT)          /* i64 element width            */
#define RUM(a) RLIBM_OP2(a, UT, BT)    /* u32 compare -> mask          */
#define RWM(a) RLIBM_OP2(a, WT, BT)    /* u64 compare -> mask          */
#define RDM(a) RLIBM_OP2(a, DT, BT)    /* f64 compare -> mask          */
#define RBM(a) RLIBM_OP(a, BT)         /* mask op / mask reduction     */

/* ------------------------------------------------------------------ */
/* Constants, copied verbatim from libm/cosf.c.                        */
#define RLIBM_C0S 0x1.0000000000002p+0      /* small range, x^0 */
#define RLIBM_C1S -0x1.00000000752fdp-1     /* small range, x^2 */
#define RLIBM_C2S 0x1.5557b658a7321p-5      /* small range, x^4 */
#define RLIBM_TINY 0x1.ffffff8p-1           /* 0 < b < 0x73000002 */

/* Range bounds on b = (bits(x) << 1); lengths are hi - lo so that a single
   unsigned wrap-around compare selects each range.  */
#define RLIBM_B_TINY 0x73000002u
#define RLIBM_B_SMALL 0x78921fb6u
#define RLIBM_B_MED 0x9d000000u
#define RLIBM_B_LARGE 0xff000000u
#define RLIBM_LEN_MED 0x246de04au
#define RLIBM_LEN_LARGE 0x62000000u
#define RLIBM_B_COS_EXTRA 0x8b400000u       /* b > this adds the p0 term */

/* Medium-range 2-word reduction constants (m * const, 64-bit wrap).  */
#define RLIBM_MED_C0 0x441529fc27ULL
#define RLIBM_MED_C1 0xa2f9836e4eULL

/* Large-range 3-word reduction constants: 512/pi split into three words.  */
#define RLIBM_LRG_W0 0xdb6295993c439041ULL
#define RLIBM_LRG_W0_HI 0xdb629599ULL
#define RLIBM_LRG_W0_LO 0x3c439041ULL
#define RLIBM_LRG_W1 0xfc2757d1f534ddc0ULL
#define RLIBM_LRG_W1_HI 0xfc2757d1ULL
#define RLIBM_LRG_W1_LO 0xf534ddc0ULL
#define RLIBM_LRG_W2 0xa2f9836e4e441529ULL
#define RLIBM_LRG_W2_HI 0xa2f9836eULL
#define RLIBM_LRG_W2_LO 0x4e441529ULL
/* Exponent breakpoints of the two "big" 3-word shift cases: s = E - 150, so
   s < 57 <=> E < 207, s == 57 <=> E == 207 and s > 57 <=> E > 207.  */
#define RLIBM_LRG_ECASE 207u
#include "../header/rlibm.h"

/* ------------------------------------------------------------------ */
/* frm helpers: the body runs in RNE and the narrowing runs in the
   caller's mode, mirroring "nearest-even interior, convert to the target
   rounding mode" of the rlibm wrappers.

   The frm CSR is only written when the caller's mode is not RNE.  The common
   case (frm == RNE, encoding 0) costs one frrm read and no fsrm at all; a
   non-RNE caller still gets the full backup / switch / restore.  The read
   carries a memory clobber so the compiler cannot move it across the CSR
   writes.                                                             */
static __attribute__((always_inline)) inline unsigned
RLIBM_CAT (RLIBM_CORE, _frm_read) (void)
{
  unsigned old;
  __asm__ volatile ("frrm %0" : "=r" (old) : : "memory");
  return old;
}

static __attribute__((always_inline)) inline void
RLIBM_CAT (RLIBM_CORE, _frm_write) (unsigned v)
{
  __asm__ volatile ("fsrm %0" : : "r" (v) : "memory");
}

/* Replace v with the constant repl on the lanes where z == c.  This is the
   exact equivalent of the scalar source's "if (z == c) use constant" chain:
   the coefficients are bit-exact constants, so no arithmetic result is
   affected.  */
static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _sel_z) (DV z, double c, DV v, double repl, size_t vl)
{
  BV hit = RDM (vmfeq_vf) (z, c, vl);
  return RD (vfmerge_vfm) (v, repl, hit, vl);
}

/* z = ((a >> 10) << 10) * 2^-64, evaluated exactly as the scalar source:
   the int64 -> double conversion rounds in the current mode (RNE here) and
   the scaling by a power of two is exact.  */
static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _red_z) (IV a, size_t vl)
{
  IV zb = RI (vsll_vx) (RI (vsra_vx) (a, 10, vl), 10, vl);
  return RD (vfmul_vf) (RI2D (zb, vl), 0x1p-64, vl);
}

/* k -= (a >> 63): the rounding correction of the reduction word.  */
static __attribute__((always_inline)) inline WV
RLIBM_CAT (RLIBM_CORE, _red_k) (WV k, IV a, size_t vl)
{
  IV sm = RI (vsra_vx) (a, 63, vl);
  return RW (vsub_vv) (k, IU (sm), vl);
}

/* fma (cospiK, cospiZ, -(sinpiK * sinpiZ)), the inner product rounded on its
   own first, exactly like the scalar source's expression.  */
static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _combine) (DV cospiK, DV cospiZ, DV sinpiK, DV sinpiZ,
                                  size_t vl)
{
  DV prod = RD (vfmul_vv) (sinpiK, sinpiZ, vl);
  DV neg = RD (vfneg_v) (prod, vl);
  return RD (vfmadd_vv) (cospiK, cospiZ, neg, vl);
}

/* 0 <= m < 2^24, c = hi * 2^32 + lo: exact high 64 bits of m * c without a
   128-bit lane.  m * c = (m * hi) * 2^32 + m * lo, both partial products fit
   in 64 bits.  */
static __attribute__((always_inline)) inline WV
RLIBM_CAT (RLIBM_CORE, _mul_hi64) (WV m, uint64_t hi, uint64_t lo, size_t vl)
{
  WV ph = RW (vmul_vv) (m, RW (vmv_v_x) (hi, vl), vl);
  WV pl = RW (vmul_vv) (m, RW (vmv_v_x) (lo, vl), vl);
  return RW (vsrl_vx) (RW (vadd_vv) (ph, RW (vsrl_vx) (pl, 32, vl), vl), 32,
                       vl);
}

/* ------------------------------------------------------------------ */
/* Table gathers.  idx holds byte offsets (8 * element index).          */
static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _gather) (BV m, WV idx, size_t vl)
{
  return GATHER (m, rlibm_cosf_table, idx, vl);
}

/* sin/cos of the reduced argument for the medium column.  */
static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _cospiz_med) (DV z, DV z2, size_t vl)
{
  DV t = RD (vfmacc_vf) (RD (vfmv_v_f) (-0x1.3bd3cc9c623a3p-14, vl),
                         0x1.03c42bb97e0aep-30, z2, vl);
  DV v = RD (vfmacc_vv) (RD (vfmv_v_f) (0x1.fffffffffffffp-1, vl), z2, t, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, -0x1.6ad140905564p-6, v,
                                      0x1.fffffe2611ef2p-1, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, 0x1.868f3be09e38p-2, v,
                                      0x1.fffe91699f62cp-1, vl);
  return v;
}

static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _sinpiz_med) (DV z, DV z2, size_t vl)
{
  DV t = RD (vfmadd_vf) (z2, 0x1.469f84cd0a117p-39,
                         RD (vfmv_v_f) (-0x1.4abbce622bdf3p-22, vl), vl);
  DV v = RD (vfmul_vv) (z, RD (vfmadd_vv) (t, z2,
                                           RD (vfmv_v_f) (0x1.921fb54442d06p-7,
                                                          vl), vl), vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, 0x1.f50866898p-20, v,
                                      0x1.8982a08p-26, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, 0x1.d99d2c356a4p-5, v,
                                      0x1.73f9baeba657fp-11, vl);
  return v;
}

/* sin/cos of the reduced argument for the large column: nine hard-to-round
   cos points and no hard-to-round sin point (as in the scalar source).  */
static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _cospiz_large) (DV z, DV z2, size_t vl)
{
  DV t = RD (vfmacc_vf) (RD (vfmv_v_f) (-0x1.3bd3cc9bc5f2ap-14, vl),
                         0x1.03c24f83d10aap-30, z2, vl);
  DV v = RD (vfmacc_vv) (RD (vfmv_v_f) (0x1.fffffffffffffp-1, vl), z2, t, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, -0x1.bb0c2d47cfd2cp-2, v,
                                      0x1.fffe266eed5ebp-1, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, -0x1.5d823ac42b395p-2, v,
                                      0x1.fffed9124fb54p-1, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, -0x1.0788e4762434p-2, v,
                                      0x1.ffff57fef756ep-1, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, -0x1.a9e8818a3af1ap-3, v,
                                      0x1.ffff91c2bf126p-1, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, -0x1.aafc551c92bf8p-4, v,
                                      0x1.ffffe579a26fp-1, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, -0x1.7dcb0e32af9b4p-4, v,
                                      0x1.ffffe98bcf4c4p-1, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, -0x1.3d5cf3c8209fp-6, v,
                                      0x1.ffffffa2ed8e4p-1, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, 0x1.8155d60fb924p-3, v,
                                      0x1.ffffa60c321cp-1, vl);
  v = RLIBM_CAT (RLIBM_CORE, _sel_z) (z, 0x1.58f335ff0f9d9p-2, v,
                                      0x1.fffee0c5cde96p-1, vl);
  return v;
}

static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _sinpiz_large) (DV z, DV z2, size_t vl)
{
  DV t = RD (vfmadd_vf) (z2, 0x1.472da2d3e540ep-39,
                         RD (vfmv_v_f) (-0x1.4abbce79b84cp-22, vl), vl);
  return RD (vfmul_vv) (z, RD (vfmadd_vv) (t, z2,
                                           RD (vfmv_v_f) (0x1.921fb54442d3ap-7,
                                                          vl), vl), vl);
}

/* ------------------------------------------------------------------ */
/* Medium column: 2-word reduction, valid for 0x78921fb6 <= b < 0x9d000000,
   i.e. s = E - 150 in [-30, 7].  p1 = m * (0xa2f9836e4e) + (p0 >> 40) keeps
   the 40-bit "2/pi * 2^k" window; the shifts are 183 - E (33 - s) and
   E - 119 (31 + s), in [26, 63] and [1, 38] for the lanes this column owns. */
static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _medium) (UV b, WV m, WV ex, BV m_med, size_t vl)
{
  WV sh33s = RW (vsub_vv) (RW (vmv_v_x) (183, vl), ex, vl);
  WV sh31s = RW (vsub_vx) (ex, 119, vl);
  WV p0 = RW (vmul_vv) (m, RW (vmv_v_x) (RLIBM_MED_C0, vl), vl);
  WV p1 = RW (vmul_vv) (m, RW (vmv_v_x) (RLIBM_MED_C1, vl), vl);
  p1 = RW (vadd_vv) (p1, RW (vsrl_vx) (p0, 40, vl), vl);
  WV k = RW (vsrl_vv) (p1, sh33s, vl);
  WV a = RW (vsll_vv) (p1, sh31s, vl);
  /* if (b > 0x8b400000) a |= ((p0 << 24) >> (33 - s)); */
  WV extra = RW (vsrl_vv) (RW (vsll_vx) (p0, 24, vl), sh33s, vl);
  BV need_extra = RUM (vmsgtu_vx) (b, RLIBM_B_COS_EXTRA, vl);
  a = RW (vmerge_vvm) (a, RW (vor_vv) (a, extra, vl), need_extra, vl);

  IV as = WI (a);
  WV kk = RLIBM_CAT (RLIBM_CORE, _red_k) (k, as, vl);
  DV z = RLIBM_CAT (RLIBM_CORE, _red_z) (as, vl);
  DV z2 = RD (vfmul_vv) (z, z, vl);
  WV idx0 = RW (vsll_vx) (RW (vand_vx) (kk, 511, vl), 3, vl);
  WV idx1 = RW (vand_vx) (RW (vadd_vx) (idx0, 1024, vl), 4095, vl);
  DV sinpiK = RLIBM_CAT (RLIBM_CORE, _gather) (m_med, idx0, vl);
  DV cospiK = RLIBM_CAT (RLIBM_CORE, _gather) (m_med, idx1, vl);
  DV cospiZ = RLIBM_CAT (RLIBM_CORE, _cospiz_med) (z, z2, vl);
  DV sinpiZ = RLIBM_CAT (RLIBM_CORE, _sinpiz_med) (z, z2, vl);
  return RLIBM_CAT (RLIBM_CORE, _combine) (cospiK, cospiZ, sinpiK, sinpiZ, vl);
}

/* ------------------------------------------------------------------ */
/* Large column: 3-word reduction, valid for 0x9d000000 <= b < 0xff000000,
   i.e. s = E - 150 in [7, 104] with three shift regimes.  p1/p2/p3 are the
   168-bit product m * (512/pi * 2^-160 ... ) built from two halves each; the
   carries between the words are propagated with unsigned compares.  */
static __attribute__((always_inline)) inline DV
RLIBM_CAT (RLIBM_CORE, _large) (WV m, WV ex, UV ex32, BV m_large, size_t vl)
{
  /* p1 = m * w0 (128 bits): p1l = low word, p1h = high word.  */
  WV p1l = RW (vmul_vv) (m, RW (vmv_v_x) (RLIBM_LRG_W0, vl), vl);
  WV p1h = RLIBM_CAT (RLIBM_CORE, _mul_hi64) (m, RLIBM_LRG_W0_HI,
                                              RLIBM_LRG_W0_LO, vl);

  /* p2 = m * w1 + p1h, keeping the low word and the carry out.  */
  WV lo1 = RW (vmul_vv) (m, RW (vmv_v_x) (RLIBM_LRG_W1, vl), vl);
  WV hi1 = RLIBM_CAT (RLIBM_CORE, _mul_hi64) (m, RLIBM_LRG_W1_HI,
                                              RLIBM_LRG_W1_LO, vl);
  WV p2l = RW (vadd_vv) (lo1, p1h, vl);
  BV c1 = RWM (vmsltu_vv) (p2l, lo1, vl);
  WV carry1 = RW (vmerge_vxm) (RW (vmv_v_x) (0, vl), 1, c1, vl);
  WV p2h = RW (vadd_vv) (hi1, carry1, vl);

  /* p3 = m * w2 + p2h: p3l / p3h.  */
  WV lo2 = RW (vmul_vv) (m, RW (vmv_v_x) (RLIBM_LRG_W2, vl), vl);
  WV hi2 = RLIBM_CAT (RLIBM_CORE, _mul_hi64) (m, RLIBM_LRG_W2_HI,
                                              RLIBM_LRG_W2_LO, vl);
  WV p3l = RW (vadd_vv) (lo2, p2h, vl);
  BV c2 = RWM (vmsltu_vv) (p3l, lo2, vl);
  WV carry2 = RW (vmerge_vxm) (RW (vmv_v_x) (0, vl), 1, c2, vl);
  WV p3h = RW (vadd_vv) (hi2, carry2, vl);

  /* The three shift regimes, expressed with E instead of s = E - 150:
       s <  57 (E <  207): k = (p3h << (7+s)) | (p3l >> (57-s))
                           a = (p3l << (7+s)) | (p2l >> (57-s))
       s == 57 (E == 207): k = p3l, a = p2l
       s >  57 (E >  207): k = (p3l << (s-57)) | (p2l >> (121-s))
                           a = (p2l << (s-57)) | (p1l >> (121-s))
     Only the regime selected for a lane is used, and in that regime both
     shift amounts are below 64, so the discarded regimes' wrapped shift
     amounts cannot affect the result.  */
  WV sh_a = RW (vsub_vx) (ex, 143, vl);                        /* 7 + s   */
  WV sh_b = RW (vsub_vv) (RW (vmv_v_x) (RLIBM_LRG_ECASE, vl), ex, vl);
                                                               /* 57 - s  */
  WV sh_c = RW (vsub_vx) (ex, RLIBM_LRG_ECASE, vl);            /* s - 57  */
  WV sh_d = RW (vsub_vv) (RW (vmv_v_x) (271, vl), ex, vl);      /* 121 - s */
  WV k_lo = RW (vor_vv) (RW (vsll_vv) (p3h, sh_a, vl),
                         RW (vsrl_vv) (p3l, sh_b, vl), vl);
  WV a_lo = RW (vor_vv) (RW (vsll_vv) (p3l, sh_a, vl),
                         RW (vsrl_vv) (p2l, sh_b, vl), vl);
  WV k_hi = RW (vor_vv) (RW (vsll_vv) (p3l, sh_c, vl),
                         RW (vsrl_vv) (p2l, sh_d, vl), vl);
  WV a_hi = RW (vor_vv) (RW (vsll_vv) (p2l, sh_c, vl),
                         RW (vsrl_vv) (p1l, sh_d, vl), vl);
  BV lt = RUM (vmsltu_vx) (ex32, RLIBM_LRG_ECASE, vl);
  BV eq = RUM (vmseq_vx) (ex32, RLIBM_LRG_ECASE, vl);
  WV k = RW (vmerge_vvm) (k_hi, k_lo, lt, vl);
  k = RW (vmerge_vvm) (k, p3l, eq, vl);
  WV a = RW (vmerge_vvm) (a_hi, a_lo, lt, vl);
  a = RW (vmerge_vvm) (a, p2l, eq, vl);

  IV as = WI (a);
  WV kk = RLIBM_CAT (RLIBM_CORE, _red_k) (k, as, vl);
  DV z = RLIBM_CAT (RLIBM_CORE, _red_z) (as, vl);
  DV z2 = RD (vfmul_vv) (z, z, vl);
  WV idx0 = RW (vsll_vx) (RW (vand_vx) (kk, 511, vl), 3, vl);
  WV idx1 = RW (vand_vx) (RW (vadd_vx) (idx0, 1024, vl), 4095, vl);
  DV sinpiK = RLIBM_CAT (RLIBM_CORE, _gather) (m_large, idx0, vl);
  DV cospiK = RLIBM_CAT (RLIBM_CORE, _gather) (m_large, idx1, vl);
  DV cospiZ = RLIBM_CAT (RLIBM_CORE, _cospiz_large) (z, z2, vl);
  DV sinpiZ = RLIBM_CAT (RLIBM_CORE, _sinpiz_large) (z, z2, vl);
  return RLIBM_CAT (RLIBM_CORE, _combine) (cospiK, cospiZ, sinpiK, sinpiZ, vl);
}

/* ------------------------------------------------------------------ */
/* Lane-parallel body: one f32 vector in, one f32 vector out, VLMAX lanes.  */
static __attribute__((always_inline)) inline FV
RLIBM_CORE (FV a, size_t vl)
{
  unsigned frm = RLIBM_CAT (RLIBM_CORE, _frm_read) ();
  if (frm != 0)
    RLIBM_CAT (RLIBM_CORE, _frm_write) (0);

  UV u = FU (a);
  UV b = RU (vsll_vx) (u, 1, vl);
  UV ex32 = RU (vand_vx) (RU (vsrl_vx) (u, 23, vl), 0xff, vl);
  /* Range masks.  Each range is selected by one wrapping subtract, so the
     comparisons on |x| cost one instruction per range.  */
  BV m_inf = RUM (vmsgeu_vx) (b, RLIBM_B_LARGE, vl);
  BV m_zero = RUM (vmseq_vx) (b, 0, vl);
  BV m_tiny = RUM (vmsltu_vx) (b, RLIBM_B_TINY, vl);
  /* The small range, 0x73000002 <= b < 0x78921fb6, needs no mask: it is the
     default value every lane starts from and the tiny/medium/large columns are
     merged over it (it ends at 0x78921fb6).  */
  BV m_med = RUM (vmsltu_vx) (RU (vsub_vx) (b, RLIBM_B_SMALL, vl),
                              RLIBM_LEN_MED, vl);
  BV m_large = RUM (vmsltu_vx) (RU (vsub_vx) (b, RLIBM_B_MED, vl),
                                RLIBM_LEN_LARGE, vl);

  /* Small range (and the base value of every lane): the source's in-range
     double polynomial.  Tiny lanes are zeroed first because the source
     returns a constant for them without any arithmetic.  */
  FV a_calc = RF (vfmerge_vfm) (a, 0.0f, m_tiny, vl);
  DV xd = WIDEN_F (a_calc, vl);
  DV x2 = RD (vfmul_vv) (xd, xd, vl);
  DV st = RD (vfmacc_vf) (RD (vfmv_v_f) (RLIBM_C1S, vl), RLIBM_C2S, x2,
                          vl);
  DV res = RD (vfmadd_vv) (x2, st, RD (vfmv_v_f) (RLIBM_C0S, vl), vl);

  /* Tiny ranges: the two constants of the scalar early returns.  */
  res = RD (vmerge_vvm) (res, RD (vfmv_v_f) (RLIBM_TINY, vl), m_tiny, vl);
  res = RD (vmerge_vvm) (res, RD (vfmv_v_f) (1.0, vl), m_zero, vl);

  if (RBM (vfirst_m) (m_med, vl) >= 0 || RBM (vfirst_m) (m_large, vl) >= 0)
    {
      WV u64 = WIDEN_U (u, vl);
      WV m = RW (vor_vx) (RW (vand_vx) (u64, 0x7fffff, vl), 0x800000, vl);
      WV ex = WIDEN_U (ex32, vl);
      if (RBM (vfirst_m) (m_med, vl) >= 0)
        {
          DV col = RLIBM_CAT (RLIBM_CORE, _medium) (b, m, ex, m_med, vl);
          res = RD (vmerge_vvm) (res, col, m_med, vl);
        }
      if (RBM (vfirst_m) (m_large, vl) >= 0)
        {
          DV col = RLIBM_CAT (RLIBM_CORE, _large) (m, ex, ex32, m_large, vl);
          res = RD (vmerge_vvm) (res, col, m_large, vl);
        }
    }

  /* One narrowing for every lane, in the caller's rounding mode.  */
  if (frm != 0)
    RLIBM_CAT (RLIBM_CORE, _frm_write) (frm);
  FV out = NARROW_F (res, vl);

  /* inf/NaN lanes: 0.0f / 0.0f exactly as the scalar source, masked so that
     INVALID is raised on those lanes only.  */
  if (RBM (vfirst_m) (m_inf, vl) >= 0)
    {
      FV zf = RF (vfmv_v_f) (0.0f, vl);
      FV nanv = NAN_DIV (m_inf, zf, zf, vl);
      out = FMERGE (out, nanv, m_inf, vl);
    }
  return out;
}

/* ABI entry: one vfloat32m8_t in and out, VLMAX(f32m8) lanes, vector calling
   convention.  RVV has no f64m16, so the group is processed as two f32m4
   halves by the core above (each half runs at VLMAX(f32m4)).  */
__attribute__((noinline,noclone,riscv_vector_cc))
vfloat32m8_t _ZGV8Nxv_cosf(vfloat32m8_t input)
{
    size_t vh = VLMAX_E32();
    vfloat32m8_t output = input;
    output = __riscv_vset_v_f32m4_f32m8(output, 0,
        RLIBM_CORE(__riscv_vget_v_f32m8_f32m4(input, 0), vh));
    output = __riscv_vset_v_f32m4_f32m8(output, 1,
        RLIBM_CORE(__riscv_vget_v_f32m8_f32m4(input, 1), vh));
    return output;
}
