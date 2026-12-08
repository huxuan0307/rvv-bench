/* SPDX-License-Identifier: BSD-3-Clause */
/* Copyright (C) 2008-2026 Advanced Micro Devices, Inc. */
/* Output of aocl-libm-ose (amd/aocl-libm-ose @155b5ab0): derived from
   src/optimized/vec/avx512/vrs16_logf.c */
/* Full license text of the source: see ../../LICENSES.md */

/* amd_aocl logf LMUL8 VLA-nomask cell.  This translation unit defines
   exactly one public entry, _ZGV8Nxv_logf, with the RVV vector calling
   convention and no mask operand.  The cell is vector-length agnostic: it has
   no length operand and selects vl = vsetvlmax_e32m8 itself, so every
   call processes VLMAX lanes (32 lanes at VLEN=128) in its own register
   group.  LMUL8 is implemented here from scratch; it never calls another
   cell.

   Provenance, the fixed-width -> VLA mapping, the tail/widening notes and the
   special path table live in ../header/amd_aocl-logf.h.  The polynomial
   coefficients are the source's real table (12 entries), defined once in
   ../common/amd_aocl/amd_aocl-logf-tables.c. */

#include <stddef.h>
#include <stdint.h>
#include <riscv_vector.h>
#include "../header/amd_aocl-logf.h"

/* ---- per-cell types and intrinsic tokens ------------------------------ */
#define AOCL_FT        f32m8
#define AOCL_IT        i32m8
#define AOCL_UT        u32m8
#define AOCL_BT        b4
#define AOCL_FV        vfloat32m8_t
#define AOCL_IV        vint32m8_t
#define AOCL_UV        vuint32m8_t
#define AOCL_BV        vbool4_t
#define AOCL_SETVLMAX  __riscv_vsetvlmax_e32m8
#define AOCL_FU(u)     __riscv_vreinterpret_v_f32m8_u32m8 (u)
#define AOCL_UF(u)     __riscv_vreinterpret_v_u32m8_f32m8 (u)
#define AOCL_UI(u)     __riscv_vreinterpret_v_u32m8_i32m8 (u)

#define AOCL_OP_(a, t)         __riscv_##a##_##t
#define AOCL_OP(a, t)          AOCL_OP_ (a, t)
#define AOCL_OP2_(a, t1, t2)   __riscv_##a##_##t1##_##t2
#define AOCL_OP2(a, t1, t2)    AOCL_OP2_ (a, t1, t2)
#define AOCL_F(a)      AOCL_OP (a, AOCL_FT)
#define AOCL_I(a)      AOCL_OP (a, AOCL_IT)
#define AOCL_U(a)      AOCL_OP (a, AOCL_UT)
#define AOCL_UM(a)     AOCL_OP2 (a, AOCL_UT, AOCL_BT)
#define AOCL_MM(a)     AOCL_OP (a, AOCL_BT)
/* broadcast one scalar constant into every lane of the cell's group */
#define AOCL_VS(a)     AOCL_F (vfmv_v_f) ((a), vl)
#define AOCL_VI(a)     AOCL_U (vmv_v_x) ((a), vl)

/* ---- flag raising: strictly separate from the returned value ----------
   The source raises the sticky flags through a scalar divide by zero
   (src/alm_special.c:48 and src/alm_special.c:52, a scalar divsd of 1.0/0.0
   for DZ and 0.0/0.0 for NV) and never touches
   errno (src/alm_special.c:67).  A RISC-V scalar divide reproduces exactly
   that: 1.0f/0.0f sets only DZ, 0.0f/0.0f sets only NV.  The operands are
   volatile so the divide is always emitted, and no CSR is ever written, so
   the caller's frm and errno are preserved.  The helper is only reached when
   the cell actually contains such a lane, so the ordinary path pays nothing
   but one mask reduction. */
static __attribute__ ((noinline)) void
aocl_logf_raise_div_by_zero (void)
{
  volatile float one = 1.0f;
  volatile float zero = 0.0f;
  volatile float quotient = one / zero;
  __asm__ __volatile__ ("" : : "f" (quotient));
}

static __attribute__ ((noinline)) void
aocl_logf_raise_invalid (void)
{
  volatile float zero = 0.0f;
  volatile float quotient = zero / zero;
  __asm__ __volatile__ ("" : : "f" (quotient));
}

/* ---- reduction + polynomial -------------------------------------------
   The body of avx512/vrs16_logf.c (entry at line 200) reduced to one inline
   routine: rebase the bit pattern by 2/3, split off the exponent into an
   integer, rebuild r, evaluate the degree-10 polynomial (POLY_EVAL_10) and
   finish with q = n*ln2 + q (avx512/vrs16_logf.c:227).  Written
   with vector-length agnostic intrinsics, so the same statement sequence
   covers every lane count of the cell. */
static __attribute__ ((always_inline)) inline AOCL_FV
aocl_logf_reduce_poly (AOCL_UV vx, size_t vl)
{
  AOCL_UV off = AOCL_VI (AOCL_LOGF_OFF);
  AOCL_UV red = AOCL_U (vsub_vv) (vx, off, vl);
  AOCL_IV nint = AOCL_I (vsra_vx) (AOCL_UI (red), AOCL_LOGF_EXPSHIFT, vl);
  red = AOCL_U (vand_vx) (red, AOCL_LOGF_MANT, vl);
  red = AOCL_U (vadd_vv) (red, off, vl);
  AOCL_FV r = AOCL_F (vfsub_vf) (AOCL_UF (red), 1.0f, vl);

  AOCL_FV x2 = AOCL_F (vfmul_vv) (r, r, vl);

  /* FMA form: every step below puts the operand that is already dead into the
     destination -- the freshly broadcast coefficient or the partial sum.  The
     destination of a fused multiply-add is its multiplicand, so each step that
     reuses r or x2 would make the compiler copy the whole live group first;
     putting the dead addend in the destination makes those copies disappear.
     The three fused operands and the single rounding of every step are
     unchanged, so every lane keeps the same bits. */
  AOCL_FV q_hi = AOCL_F (vfmacc_vf) (
      AOCL_F (vfmacc_vf) (AOCL_VS (amd_aocl_logf_poly[8]),
                          amd_aocl_logf_poly[9], r, vl),
      amd_aocl_logf_poly[10], x2, vl);
  AOCL_FV q_lo = AOCL_F (vfmacc_vv) (
      AOCL_F (vfmacc_vf) (AOCL_VS (amd_aocl_logf_poly[4]),
                          amd_aocl_logf_poly[5], r, vl),
      AOCL_F (vfmacc_vf) (AOCL_VS (amd_aocl_logf_poly[6]),
                          amd_aocl_logf_poly[7], r, vl), x2, vl);
  AOCL_FV q_ll = AOCL_F (vfmacc_vv) (
      AOCL_F (vfmacc_vf) (AOCL_VS (amd_aocl_logf_poly[0]),
                          amd_aocl_logf_poly[1], r, vl),
      AOCL_F (vfmacc_vf) (AOCL_VS (amd_aocl_logf_poly[2]),
                          amd_aocl_logf_poly[3], r, vl), x2, vl);
  AOCL_FV x4 = AOCL_F (vfmul_vv) (x2, x2, vl);
  q_lo = AOCL_F (vfmacc_vv) (q_ll, q_lo, x4, vl);
  /* POLY_EVAL_10 finishes with fma (q_hi, x8, q_lo) where x8 = x4*x4.  For
     |r| < 2^-18 that product is subnormal and inexact, so the source raises
     UF for inputs close to 1 (the scalar reference avoids it by branching to
     log1p).  A log cell must raise only NX for a positive finite input here,
     so the two factors are associated differently: q_hi*x4 stays normal for
     every reachable |r| >= 2^-23 (|q_hi*x4| >= 2^-97) and the closing FMA
     rounds once.  The r^8 term is then the same summand up to its own
     rounding (< 2^-24 relative), r = 0 still gives exactly +0, and every
     other statement keeps the source's order and rounding. */
  q_hi = AOCL_F (vfmul_vv) (q_hi, x4, vl);
  AOCL_FV q = AOCL_F (vfmacc_vv) (q_lo, q_hi, x4, vl);

  AOCL_FV nval = AOCL_F (vfcvt_f_x_v) (nint, vl);

  /* vrs4_logf.c:212 unchanged: one fusion n*ln2 + q against the source's
     single f32 ln2. */
  AOCL_FV q_up = AOCL_F (vfmacc_vf) (q, AOCL_LOGF_LN2, nval, vl);

  /* NX on the lanes whose reduction is exact.  A power-of-two input reduces to
     r = 0 and q = +0, so the fusion above is only round(n*ln2): for many k
     that product is exactly representable (every |k| <= 12, plus part of the
     two-multiples up to 144), and then the lane returns k*ln2 with no flag at
     all, while the frozen gate
     (single/libmvec/script/accuracy/mpfr_accuracy.py:1910-1929
     _logf_required_flags) requires NX for every positive finite input other
     than 1.  The mask below covers that whole input class (mantissa field
     zero and x != 1) instead of enumerating k; the flag is raised by a
     separate discarded scalar operation (the block below), so it cannot
     change any returned bit.  Selecting a two-term ln2 value instead
     was the previous version: it is bit-identical only under RNE and falls
     one ulp below the fusion under RDN (x = 2 -> 0x3f317217), which violates
     the frozen rounding order. */
  AOCL_BV m_pow2 = AOCL_UM (vmseq_vx) (
      AOCL_U (vand_vx) (vx, AOCL_LOGF_MANT, vl), 0, vl);
  AOCL_BV m_tail = AOCL_MM (vmand_mm) (
      m_pow2, AOCL_UM (vmsne_vx) (vx, AOCL_LOGF_ONE, vl), vl);
  if (__builtin_expect (AOCL_MM (vcpop_m) (m_tail, vl) != 0, 0))
    {
      /* NX witness: 1.0f + ln2_lo lies strictly between 1 and 1 - 2^-24
         (|ln2_lo| = 1.02 * 2^-29 < 2^-24), so this one scalar addition is
         inexact in every rounding mode and raises NX and nothing else, while
         the result is discarded (the returned value is the fusion above).
         Kept inline: a call here would make the vector entry spill every
         callee-saved vector register around it. */
      volatile float one = 1.0f;
      volatile float lo = AOCL_LOGF_LN2_LO;
      volatile float witness = one + lo;
      __asm__ __volatile__ ("" : : "f" (witness));
    }
  return q_up;
}

/* ---- +1 fixup ----------------------------------------------------------
   log(1) is exactly +0 in every rounding mode and the frozen gate rejects a
   -0 sign (single/libmvec/script/accuracy/mpfr_accuracy.py:2010-2013).  The
   source's statement sequence alone does not guarantee it: with r = +0 the
   negative coefficients make -0 products, and (-0) + (+0) is -0 under RDN, so
   q_ll, q_lo and q all collapse to -0 and the closing fma(+0, ln2, -0) keeps
   -0.  The bits of the original +1 input pattern are therefore pinned to +0
   on both return paths.  This is a bit select, not an arithmetic step: no
   rounding order changes, and x = 1 is exact and sets no flag (it is excluded
   from the NX mask above). */
static __attribute__ ((always_inline)) inline AOCL_FV
aocl_logf_pin_one_to_zero (AOCL_FV value, AOCL_UV vx, size_t vl)
{
  AOCL_BV m_one = AOCL_UM (vmseq_vx) (vx, AOCL_LOGF_ONE, vl);
  return AOCL_UF (AOCL_U (vmerge_vvm) (AOCL_FU (value), AOCL_VI (0u), m_one, vl));
}

/* ---- cold path: every lane that the source sends to logf_specialcase ----
   The source tests the whole group with the unsigned compare at
   avx512/vrs16_logf.c:206 and, when any lane trips it, hands the group to
   logf_specialcase (subnormal normalisation, the four bit patterns and the
   flag raising).  This is that branch, kept out of the hot path.  It still
   evaluates the polynomial: a positive finite lane of the group is a genuine
   logf input and must round and flag exactly as it would on the hot path. */
static __attribute__ ((noinline, riscv_vector_cc)) AOCL_FV
aocl_logf_special (AOCL_FV x)
{
  size_t vl = AOCL_SETVLMAX ();
  AOCL_UV vx = AOCL_FU (x);
  AOCL_UV absv = AOCL_U (vand_vx) (vx, AOCL_LOGF_ABS, vl);

  AOCL_BV m_zero = AOCL_UM (vmseq_vx) (absv, 0, vl);
  AOCL_BV m_nan = AOCL_UM (vmsgtu_vx) (absv, AOCL_LOGF_PINF, vl);
  AOCL_BV m_pinf = AOCL_UM (vmseq_vx) (vx, AOCL_LOGF_PINF, vl);
  AOCL_BV m_neg = AOCL_UM (vmsne_vx) (AOCL_U (vand_vx) (vx, AOCL_LOGF_SIGN, vl),
                                     0, vl);
  AOCL_BV m_sub = AOCL_MM (vmand_mm) (
      AOCL_UM (vmsltu_vx) (vx, AOCL_LOGF_MIN, vl),
      AOCL_UM (vmsne_vx) (vx, 0, vl), vl);

  /* Subnormal lanes, exactly the scalar normalisation of
     src/optimized/logf.c:175-176 (ux = bits(x * 2^23); ux -= 23 << 23): the
     multiply is exact and only rewrites the exponent field, so the same
     pattern is built here with integer arithmetic.  With v the subnormal
     mantissa, k its leading bit and the scaled exponent field k+1, the
     pattern after the subtraction is ((k-22) << 23) | ((v << (23-k)) & MANT);
     the field wraps for the smallest inputs, which is what the arithmetic
     shift of the reduction expects. */
  AOCL_BV m_nosub = AOCL_MM (vmnot_m) (m_sub, vl);
  AOCL_UV src = AOCL_U (vmerge_vvm) (vx, AOCL_VI (1u), m_nosub, vl);
  AOCL_UV kbits = AOCL_FU (AOCL_F (vfcvt_f_xu_v) (src, vl));
  AOCL_UV kexp = AOCL_U (vsub_vx) (AOCL_U (vsrl_vx) (kbits, AOCL_LOGF_EXPSHIFT, vl),
                                  AOCL_LOGF_BIAS, vl);
  AOCL_UV sh = AOCL_U (vrsub_vx) (kexp, 23u, vl);
  AOCL_UV field = AOCL_U (vsll_vx) (AOCL_U (vsub_vx) (kexp, 22u, vl),
                                    AOCL_LOGF_EXPSHIFT, vl);
  AOCL_UV mant = AOCL_U (vand_vx) (AOCL_U (vsll_vv) (vx, sh, vl),
                                  AOCL_LOGF_MANT, vl);
  AOCL_UV subpat = AOCL_U (vor_vv) (field, mant, vl);

  AOCL_UV inp = AOCL_U (vmerge_vvm) (vx, subpat, m_sub, vl);
  /* Zero, negative, +Inf and NaN carry no reduction input; 1.0 is the only
     pattern whose reduction is exact, so a group of only special lanes
     raises no flag of its own. */
  AOCL_BV m_blank = AOCL_MM (vmor_mm) (
      AOCL_MM (vmor_mm) (m_zero, m_neg, vl),
      AOCL_MM (vmor_mm) (m_pinf, m_nan, vl), vl);
  inp = AOCL_U (vmerge_vvm) (inp, AOCL_VI (AOCL_LOGF_ONE), m_blank, vl);

  AOCL_FV q = aocl_logf_reduce_poly (inp, vl);
  AOCL_UV qbits = AOCL_FU (q);

  /* Bit-pattern returns of the scalar special path (logf.c:150-177). */
  AOCL_BV m_quiet = AOCL_UM (vmsne_vx) (
      AOCL_U (vand_vx) (vx, AOCL_LOGF_QNANBIT, vl), 0, vl);
  AOCL_BV m_snan = AOCL_MM (vmand_mm) (m_nan, AOCL_MM (vmnot_m) (m_quiet, vl), vl);
  AOCL_BV m_live = AOCL_MM (vmnot_m) (
      AOCL_MM (vmor_mm) (m_zero, m_nan, vl), vl);
  AOCL_BV m_negreal = AOCL_MM (vmand_mm) (m_neg, m_live, vl);

  AOCL_UV qbnan = AOCL_U (vmerge_vvm) (vx, AOCL_VI (AOCL_LOGF_QNAN_BITS), m_snan,
                                      vl);
  qbits = AOCL_U (vmerge_vvm) (qbits, qbnan, m_nan, vl);
  qbits = AOCL_U (vmerge_vvm) (qbits, AOCL_VI (AOCL_LOGF_QNAN_BITS), m_negreal,
                               vl);
  qbits = AOCL_U (vmerge_vvm) (qbits, AOCL_VI (AOCL_LOGF_PINF_BITS), m_pinf, vl);
  qbits = AOCL_U (vmerge_vvm) (qbits, AOCL_VI (AOCL_LOGF_NINF_BITS), m_zero, vl);

  /* x = 1.0 keeps its original pattern in a mixed group; pin it to +0 after
     the special-value merges (see aocl_logf_pin_one_to_zero). */
  AOCL_BV m_one = AOCL_UM (vmseq_vx) (vx, AOCL_LOGF_ONE, vl);
  qbits = AOCL_U (vmerge_vvm) (qbits, AOCL_VI (0u), m_one, vl);

  if (__builtin_expect (AOCL_MM (vcpop_m) (m_zero, vl) != 0, 0))
    aocl_logf_raise_div_by_zero ();
  AOCL_BV m_nv = AOCL_MM (vmor_mm) (m_negreal, m_snan, vl);
  if (__builtin_expect (AOCL_MM (vcpop_m) (m_nv, vl) != 0, 0))
    aocl_logf_raise_invalid ();

  return AOCL_UF (qbits);
}

/* ---- hot body: one frame, one exit -------------------------------------
   The dispatch above is this cell's only cold call site and it is a sibling
   call taken before any hot value exists, so the hot arithmetic itself never
   lives across a call.  Keeping that arithmetic inline in the entry still
   leaves the entry owning the frame, and the sibling call then makes the
   entry's spill layout serve two restore points: the hot return and the
   restore before the cold jump.  For LMUL8 the entry pays that second
   point's address computation on every call (prologue li/mul/csrr/srli/
   slli/sub => vl8re32 restore offsets).  Out of line, the hot body is a
   single-exit leaf whose spill layout is computed once, and the entry
   becomes a two-target dispatcher that owns no frame at all.
   The statements below are the ones the entry used to run inline; the
   operand order, coefficients and rounding are unchanged, so every lane
   keeps the same bits. */
static __attribute__ ((noinline, riscv_vector_cc)) AOCL_FV
aocl_logf_hot (AOCL_FV x, size_t vl)
{
  AOCL_UV vx = AOCL_FU (x);
  AOCL_FV q = aocl_logf_reduce_poly (vx, vl);
  return aocl_logf_pin_one_to_zero (q, vx, vl);
}

/* ---- entry -------------------------------------------------------------
   _ZGV8Nxv_logf: N => no mask operand, x => vector calling convention,
   VLEN agnostic.  The caller may pass any vl; this cell always works at
   VLMAX, so no lane is left as a tail lane. */
__attribute__ ((noinline, noclone, riscv_vector_cc)) AOCL_FV
_ZGV8Nxv_logf (AOCL_FV x)
{
  size_t vl = AOCL_SETVLMAX ();
  AOCL_UV vx = AOCL_FU (x);

  /* cond = (vx - IMPBIT >= PINFBITPATT - IMPBIT), unsigned, so it is true for
     zero, subnormal, +Inf, NaN and every negative pattern, false for a
     positive normal input (avx512/vrs16_logf.c:206). */
  AOCL_UV span = AOCL_U (vsub_vx) (vx, AOCL_LOGF_MIN, vl);
  AOCL_BV m_in = AOCL_UM (vmsltu_vx) (span, AOCL_LOGF_SPAN, vl);
  if (__builtin_expect (AOCL_MM (vcpop_m) (m_in, vl) != vl, 0))
    return aocl_logf_special (x);

  /* Every lane of the group is a positive normal here, so the reduction and
     the frozen n*ln2 + q fusion are all that the entry needs (vrs4_logf.c:212),
     plus the +1 -> +0 bit pin (aocl_logf_pin_one_to_zero). */
  /* Fast path: the hot body is its own leaf, so this entry keeps no frame and
     the cold sibling call below no longer shapes the hot spill layout. */
  return aocl_logf_hot (x, vl);
}
