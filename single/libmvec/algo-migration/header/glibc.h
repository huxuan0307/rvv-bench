/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2018-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/ieee754/flt-32/s_cosf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* GNU libc flt-32 cosf on RVV: declarations shared by the four VLA-nomask
   cells cosf/glibc-cosf_m{1,2,4,8}.c.  Each cell is one self-contained
   translation unit; only the constant table in common/glibc/glibc-cosf-tables.c
   is shared, and it is referenced, never copied.

   Upstream algorithm
   ------------------
   sysdeps/ieee754/flt-32/{s_cosf.c,s_sincosf.h,s_sincosf_data.c,
   sincosf_poly.h} at the TOINT_INTRINSICS == 0 arm, which is the RISC-V
   generic configuration this repository targets.  The scalar kernel computes
   in double, reduces with one multiply-subtract against
   hpi_inv = 0x1.45F306DC9C883p+23 = (2/pi)*2^24 and IMAG = 0x800000 >> 24,
   and evaluates the cosine polynomial of sinf_poly() selected by the quadrant
   parity.  Because TOINT_INTRINSICS == 0 the scalar code computes
   n = ((int32_t) (y * hpi_inv) + IMAG) >> 24, i.e. the quadrant lands in
   bits 24..31; the cells keep the same integer expression on the widened
   double value.

   Vector structure
   ----------------
   * cosf returns 1.0f for |y| < 2^-12 without touching the underflow flags.
     The cells merge 0.0f into the reduction input for those lanes and merge
     1.0f into the result afterwards, so the inactive polynomial work cannot
     raise a spurious inexact flag.
   * |y| >= 120 (and inf/nan) cannot be range-reduced by the single-step
     multiply: those lanes take the scalar libm cosf, which also supplies
     Payne-Hanek reduction, NaN quieting and Inf EDOM.  A register that holds
     any such lane is recomputed as a whole register, which makes a mixed
     vector exact rather than approximate.
   * Every remaining lane uses the same reduction.  The scalar's direct branch
     (abstop12(y) < abstop12(pi/4)) is exactly the n == 0 case of it, because
     the scalar's own direct branch is the conservative |y| < 0.75 test.
   * glibc's __sincosf_table entry 1 is entry 0 with the cosine polynomial
     negated ("the 2nd entry computes -cos (x) rather than cos (x) to get
     negation for free").  The cells read entry 0 only and apply that sign as
     an exact vfneg of the rounded cosine result when (n & 2).  Both the sine
     and the cosine polynomial are evaluated because sinf_poly() selects one
     of them by the quadrant parity.
   * The entries compute the RNE result whatever frm the caller selected and
     restore the caller's frm, which is the released GLIBC_2.45 contract the
     ABI suite checks (all five legal frm values must give the same bits).

   Accuracy contract
   -----------------
   Experimental RNE evaluation against the MPFR512 corpus (100095 cosf points,
   x in [-32,32) plus structured pi/2-multiple and branch-boundary points):
   every sample is within 1 encoding step of the correctly rounded float32
   result.  The published scalar figure is worst-case 0.5607 ULP.  Non-RNE frm
   is not validated.  No operation in the reduction is contracted away: the
   multiply-subtract is one fused op, matching the scalar's double rounding of
   n*pi/2.

   Constant table
   --------------
   __sincosf_table is the flt-32 sincos_t of sincosf_poly.h.  Its definition
   lives in common/glibc/glibc-cosf-tables.c, which holds entry 0 only: the
   fields cosf actually reads.  Entry 1 (the negated cosine polynomial) and
   glibc's sign[4] array are not referenced by any cell -- the kernels apply
   both signs as exact bit-level negations -- so they are not carried over. */

#ifndef GLIBC_COSF_H
#define GLIBC_COSF_H

/* Entry 0 of the glibc flt-32 sincos_t, restricted to the members the cosine
   kernels read, in the upstream declaration order.  hpi_inv and hpi are the
   reduction constants; c0..c4 is the cosine polynomial and s1..s3 the sine
   polynomial of sinf_poly(), both coefficients of x^k in double. */
struct glibc_cosf_data {
  double hpi_inv, hpi, c0, c1, c2, c3, c4, s1, s2, s3;
};

extern const struct glibc_cosf_data glibc_cosf_data;

#endif /* GLIBC_COSF_H */
