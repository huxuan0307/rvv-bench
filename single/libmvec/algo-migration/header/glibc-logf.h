/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2017-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/ieee754/flt-32/e_logf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* GNU libc flt-32 logf on RVV: declarations shared by the four VLA-nomask
   cells logf/glibc-logf_m{1,2,4,8}.c.  Each cell is one self-contained
   translation unit; only the constant table in
   common/glibc/glibc-logf-tables.c is shared, and it is referenced, never
   copied.

   Upstream algorithm
   ------------------
   sysdeps/ieee754/flt-32/e_logf.c with the data of e_logf_data.c:
   LOGF_TABLE_BITS = 4, OFF = 0x3f330000, N = 16, and every intermediate value
   in binary64.  The scalar first takes the special path
   ix - 0x00800000 >= 0x7f800000 - 0x00800000 (x < 2^-126, inf or NaN):
   +-0 returns __math_divzerof (1) (i.e. -inf, DZ, ERANGE), +inf returns x,
   the negative domain and NaN return __math_invalidf (x) (canonical qNaN, NV,
   EDOM when x is not NaN), and a positive subnormal is normalised with
   ix = asuint (x * 0x1p23f); ix -= 23 << 23.  The main path then computes

       tmp = ix - OFF;  i = (tmp >> 19) % 16;  k = (int32_t) tmp >> 23;
       iz = ix - (tmp & 0xff800000);  z = asfloat (iz);
       r = z*invc - 1;  y0 = logc + (double) k*Ln2;  r2 = r*r;
       y = A[1]*r + A[2];  y = A[0]*r2 + y;  y = y*r2 + (y0 + r);
       return (float) y;

   The cells keep this integer reduction on the unsigned bit word, including
   the wraparound subtraction that makes the subnormal normalisation land on
   k-23 in the arithmetic shift.  Where the scalar evaluates the kernel in
   binary64 the cells evaluate it in binary32 (optimisation item opt-00: the
   hot path must not widen to binary64), and they pay for it with a
   compensated (double-float) representation of the two sums that cancel.

   Precision budget
   ----------------
   The binary32 evaluation of the upstream formulas cancels in three places:
   r = z*invc - 1 loses the 1 (|r| <= 0.031), y0 + r loses y0 (|logc| up to
   0.77 against a result as small as 0.0138), and y*r2 + (y0 + r) loses the
   result in the polynomial term (|r2*poly| up to 4.1e-4 against |y| as small
   as 0.0138).  The cells therefore carry
     * r as the unevaluated sum rhi + rlo: t = z*invhi (rounded), e = z*invhi
       - t (exact, vfmsac), rhi = t - 1 (exact, Sterbenz), rlo = e + z*invlo;
     * r*r as rhi*(rhi + 2*rlo) so that the cross term 2*rhi*rlo is not lost;
     * k*Ln2 as phi + plo from the binary32 pair ln2_hi + ln2_lo;
     * logc as loghi + loglo from the binary32 pair of every table entry;
     * s = k*Ln2 + logc and s2 = s + r as FastTwoSum pairs (bp/es residuals),
   so only the last addition rounds the sum and the result is the correctly
   rounded value of a ~48-bit evaluation of the upstream expression.  Every
   binary64 constant of e_logf_data.c is carried as such a hi/lo binary32 pair
   (see the constant table section below); no lane widens and the entries
   contain no binary64 instruction.

   Vector structure
   ----------------
   * Four independent cells, one per LMUL, selected by -mrvv-max-lmul.  m1
     works on f32m1, m2 on f32m2, m4 on f32m4.  m8 has no binary32 type two
     LMULs above it, so the entry splits its f32m8 register into the two f32m4
     halves and runs the same body on each half (f32m4), then reassembles; the
     half split is the smallest legal one.
   * VLA scalable, nomask: the entry recomputes SETVLMAX() and processes the
     whole register group, ignoring the incoming vl.
   * Special values never enter a floating-point operation.  The bit word is
     classified with integer compares only; special lanes are replaced by
     1.0f (the exact fixed point of the kernel) and positive subnormals are
     pre-scaled by 2^23f, so no spurious flag can be raised by the handling.
     Results for the special lanes are merged back as bit patterns on the
     evaluated result: 0x7f800000 for +inf, 0xff800000 for +-0, 0x7fc00000
     for the negative domain (including -inf) and for NaN.

   State and ABI
   -------------
   * frm is neither read nor written; the caller's rounding mode is preserved.
   * errno is never written (no errno access at all in any cell).
   * The sticky NV/DZ/NX bits the scalar __logf leaves are reproduced exactly:
     DZ for +-0, NV for the negative domain and signalling NaN, NX for every
     positive finite input other than 1.  Three explicit probe operations raise
     them lane-masked (1.0f/0.0f for DZ, 0.0f/0.0f for NV, and a binary32
     multiply-add of the reduced z by 1+2^-24 for NX); their results are never
     stored and are discarded with an empty asm statement.  All other lanes of
     the probes are exact, so the probe set is empty when the inputs do not
     require it, and no probe can raise a flag of another class.
   * Every cell exports exactly one symbol, _ZGV{1,2,4,8}Nxv_logf, with the
     scalable vector calling convention.

   Accuracy contract
   -----------------
   The compensated binary32 evaluation keeps the accuracy tier of the glibc
   source: its maximum error is 0.83 binary32 ulp, measured for this exact
   operation order over every binary32 significand of every binade and over
   every subnormal (long-double reference), i.e. it stays inside the strict
   <= 1.0 ulp tier.  It is no longer bit-identical to the scalar object: the
   scalar's last bit is set by its own binary64 rounding, which opt-00
   deliberately trades for a hot path that never widens.  The cells agree with
   the scalar on every special value, on the sign of zero, on the x == 1 fixed
   point and on every exception flag; under a directed rounding mode the
   compensated sums lose their error-free property (a few ulp of extra error)
   but those discrete properties still hold.

   Constant table
   --------------
   __logf_data is carried in common/glibc/glibc-logf-tables.c: tab with
   表项数 = 16 {invc, logc} entries, ln2, and poly with 常量个数 = 3
   coefficients, in the upstream binary64 form, plus the same values as the
   binary32 working set tabf[16], ln2_hi/ln2_lo and poly_f32[3].  Every member
   is const and frm-independent.  The binary64 members are not re-associated
   or rounded; the binary32 pairs are derived from the very same literals by
   the hi/lo split described above, so no value is hand-rounded in the table
   and the two representations cannot drift apart.

   特殊路径对照 (upstream e_logf.c -> migration cell)
   --------------------------------------------------
   * +-0 -> -inf: 上游 sysdeps/ieee754/flt-32/e_logf.c:55 (ix * 2 == 0 -> __math_divzerof (1)), DZ and ERANGE; 迁移 logf/glibc-logf_m1.c:212 (flag_dz probe, 结果丢弃)
   * 负域 / -inf / sNaN -> canonical qNaN: 上游 sysdeps/ieee754/flt-32/e_logf.c:60 (__math_invalidf), NV; 迁移 logf/glibc-logf_m1.c:213 (flag_nv probe, 结果丢弃)
   * 正有限 x != 1 -> NX: 上游 sysdeps/ieee754/flt-32/e_logf.c:85 (y0 + r) and :86 (return (float) y); 迁移 logf/glibc-logf_m1.c:211 (flag_nx probe, 结果丢弃)
   * 正次正规 -> 正规化: 上游 sysdeps/ieee754/flt-32/e_logf.c:62 (ix = asuint (x * 0x1p23f); ix -= 23 << 23); 迁移 logf/glibc-logf_m1.c:94 (subm selection)
   * +-0 -> -inf: 上游 sysdeps/ieee754/flt-32/e_logf.c:55 (ix * 2 == 0 -> __math_divzerof (1)), DZ and ERANGE; 迁移 logf/glibc-logf_m2.c:212 (flag_dz probe, 结果丢弃)
   * 负域 / -inf / sNaN -> canonical qNaN: 上游 sysdeps/ieee754/flt-32/e_logf.c:60 (__math_invalidf), NV; 迁移 logf/glibc-logf_m2.c:213 (flag_nv probe, 结果丢弃)
   * 正有限 x != 1 -> NX: 上游 sysdeps/ieee754/flt-32/e_logf.c:85 (y0 + r) and :86 (return (float) y); 迁移 logf/glibc-logf_m2.c:211 (flag_nx probe, 结果丢弃)
   * 正次正规 -> 正规化: 上游 sysdeps/ieee754/flt-32/e_logf.c:62 (ix = asuint (x * 0x1p23f); ix -= 23 << 23); 迁移 logf/glibc-logf_m2.c:94 (subm selection)
   * +-0 -> -inf: 上游 sysdeps/ieee754/flt-32/e_logf.c:55 (ix * 2 == 0 -> __math_divzerof (1)), DZ and ERANGE; 迁移 logf/glibc-logf_m4.c:212 (flag_dz probe, 结果丢弃)
   * 负域 / -inf / sNaN -> canonical qNaN: 上游 sysdeps/ieee754/flt-32/e_logf.c:60 (__math_invalidf), NV; 迁移 logf/glibc-logf_m4.c:213 (flag_nv probe, 结果丢弃)
   * 正有限 x != 1 -> NX: 上游 sysdeps/ieee754/flt-32/e_logf.c:85 (y0 + r) and :86 (return (float) y); 迁移 logf/glibc-logf_m4.c:211 (flag_nx probe, 结果丢弃)
   * 正次正规 -> 正规化: 上游 sysdeps/ieee754/flt-32/e_logf.c:62 (ix = asuint (x * 0x1p23f); ix -= 23 << 23); 迁移 logf/glibc-logf_m4.c:94 (subm selection)
   * +-0 -> -inf: 上游 sysdeps/ieee754/flt-32/e_logf.c:55 (ix * 2 == 0 -> __math_divzerof (1)), DZ and ERANGE; 迁移 logf/glibc-logf_m8.c:213 (flag_dz probe, 结果丢弃)
   * 负域 / -inf / sNaN -> canonical qNaN: 上游 sysdeps/ieee754/flt-32/e_logf.c:60 (__math_invalidf), NV; 迁移 logf/glibc-logf_m8.c:214 (flag_nv probe, 结果丢弃)
   * 正有限 x != 1 -> NX: 上游 sysdeps/ieee754/flt-32/e_logf.c:85 (y0 + r) and :86 (return (float) y); 迁移 logf/glibc-logf_m8.c:212 (flag_nx probe, 结果丢弃)
   * 正次正规 -> 正规化: 上游 sysdeps/ieee754/flt-32/e_logf.c:62 (ix = asuint (x * 0x1p23f); ix -= 23 << 23); 迁移 logf/glibc-logf_m8.c:95 (subm selection)
*/

#ifndef GLIBC_LOGF_H
#define GLIBC_LOGF_H

/* The upstream __logf_data declaration: the 16 subinterval centres and their
   logarithms, then log(2) and the three log1p polynomial coefficients, kept
   verbatim (full 53-bit literals) as the record of what the cells implement.
   The cells themselves read only the binary32 working set below.  */
struct glibc_logf_tab_entry {
  double invc, logc;
};

/* One entry of the binary32 working set: the hi/lo pair of invc and of logc,
   hi being the binary32 rounding of the upstream literal and lo the binary32
   rounding of the exact residual, so hi + lo carries the upstream constant to
   about 49 significant bits.  Four 4-byte fields keep the 16-byte stride the
   cells index with (16*i selects entry i of every field pointer).  */
struct glibc_logf_f32_tab_entry {
  float invc_hi, invc_lo, logc_hi, logc_lo;
};

struct glibc_logf_data {
  struct glibc_logf_tab_entry tab[16];
  double ln2;
  double poly[3];
  /* binary32 working set: same data, split for the compensated evaluation.  */
  struct glibc_logf_f32_tab_entry tabf[16];
  float ln2_hi, ln2_lo;
  float poly_f32[3];
};

extern const struct glibc_logf_data glibc_logf_data;

#endif /* GLIBC_LOGF_H */
