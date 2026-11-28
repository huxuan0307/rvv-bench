/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/aarch64/fpu/sve/cosf.c and sysdeps/aarch64/fpu/sve/sv_trigf_fallback.h (upstream commit 083fdd7664c8b5ffba0e24d3e099ab26f8611829). */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* Algorithm notes and constant data of the arm_sve single-precision vector
   cosine source.  The four delivery cells are the VLA nomask cells
   cosf/arm_sve-cosf_m{1,2,4,8}.c; each of them is a standalone translation
   unit that includes this header and instantiates the file-local kernel for
   its own vfloat32m<LMUL>_t.

   Algorithm source
   ----------------
   GNU libc sysdeps/aarch64/fpu/sve/cosf.c together with the helper header
   sysdeps/aarch64/fpu/sve/sv_trigf_fallback.h (LGPL-2.1-or-later).  Upstream
   commit of the reference checkout: 083fdd7664c8b5ffba0e24d3e099ab26f8611829.

   The scalar-visible algorithm of the source kernel is

     q  = rint (x * 2/pi + shift),  shift = 0x1.800002p+23   (sets q bit 0/1)
     n  = q - shift
     r  = ((x + n*neg_pio2_1) + n*neg_pio2_2) + n*neg_pio2_3
     f  = FTSSEL (r, q)        bit0 -> 1.0f, bit1 -> negate
     r2 = FTSMUL (r, q)        sign of r*r taken from q bit0
     y  = FTMAD (FTMAD (FTMAD (FTMAD (FTMAD (0, r2, 4), r2, 3), r2, 2),
                        r2, 1), r2, 0)
     cos = f * y

   and, for lanes with |x| >= 0x1p20, large_range_reduction() produces a
   remainder in [-pi/4, pi/4] plus a quadrant; the quadrant is incremented by
   one and the same FTSSEL/FTSMUL/FTMAD chain is applied before
   svsel(special, cos, y).  Lanes with |x| = inf or NaN are excluded from that
   select, so the fast path result (NaN) is returned for them.

   SVE trigonometric instructions, replaced
   ----------------------------------------
   The three SVE trig instructions are re-expressed with plain RVV arithmetic
   and integer bit selection; no lane evaluates a different expression than
   the corresponding SVE lane, so the polynomial and the reduction stay
   bit-identical to the source.

   * FTSSEL (r, ctl): the source instruction replaces the element by 1.0f
     when bit0 of ctl is set and negates the selected element when bit1 is
     set.  Ported as vfmerge (bit0 selects 1.0f) followed by an integer xor of
     the sign bit of the bit pattern, built as (ctl & 2) << 30, or, in the
     cells that freeze the masked-negate form, as one masked vfneg.  Both the
     selection and the sign flip are pure bit operations; the SVE ordering
     (select first, then negate) is preserved, and the two forms are bit-exact
     against each other because float negation is exactly a sign-bit flip.
   * FTSMUL (r, ctl): the instruction computes r*r and writes the sign of ctl
     bit0 into the product.  The only consumer of that sign is FTMAD's row
     selection, and FTMAD multiplies by |r2| anyway, so the port keeps
     r2 = r*r (unsigned magnitude) and carries the row choice in a mask
     instead ("cos row" = bit0 of ctl set).  This is also why a NaN product
     needs no special case: |NaN| = NaN and the row choice does not change
     the NaN result.
   * FTMAD (y, r2, imm): the instruction selects coefficient row imm (rows
     0..4 sine, rows 8..12 cosine) from the sign bit of r2 and evaluates
     y*|r2| + row[imm] with one rounding.  The port merges the two hard-wired
     coefficients of imm with one scalar broadcast plus a scalar merge
     (vfmerge_vfm) and evaluates the fused multiply-add with vfmacc_vv, so
     each lane performs exactly one fma per step and no lane evaluates a dead
     operation (which would perturb the sticky exception flags).  The
     coefficient rows below are the ARM-hard-wired single-precision FTMAD
     table (also documented in the ARM ARM and implemented in QEMU
     target/arm/tcg/sve_helper.c), so the polynomial is the same as the
     source's, including the fact that they are the instruction's
     approximations (e.g. the sine cubic coefficient is not exactly -1/6),
     which is what the published 1.56 + 0.5 ULP / 2.65 + 0.5 ULP bounds
     belong to.

   Remaining deviations from the source kernel
   -------------------------------------------
   1. The public SVE predicate argument is dropped (nomask VLA entry); the
      kernel runs with an all-ones mask over the full VLMAX of the cell.
   2. large_range_reduction() uses FRINTA (round to nearest, ties away from
      zero), which RVV does not have as a single instruction; the port uses
      vfcvt with the RMM rounding mode (__RISCV_FRM_RMM), i.e. the same
      rounding direction, and converts the integer back to float exactly.
   3. The large-argument entry test is the RVV floating-point compare
      vmfge.vf (|x|, 0x1p20) rather than a bit-pattern test, and RVV's
      vmfge is signaling: a NaN operand makes it compare false, so NaN
      lanes stay on the fast path and return NaN (the source's svacge is
      FACGE, a quiet compare, so it is also false for a NaN lane), while
      +/-Inf satisfies it and enters the cold call, where the source's
      svaclt is mirrored by vmflt.vf (|x| < Inf) and filters +/-Inf out of
      the select.  Returned values therefore match the source for these
      lanes; the sticky exception flags do not.  The signaling compare
      raises NV for a quiet NaN input (ARM's FACGE is quiet), and the entry
      evaluates its fast-path polynomial for every lane before the select,
      so a lane whose range reduction overflows (FLT_MAX) computes
      0 * |r^2| with r = +/-Inf and raises NV|OF even though its result is
      taken from the cold path.  Both are recorded as known state
      deviations in the migration evidence README section 3.1
      (migrate-arm_sve-20261127-053521).
   4. The table gathers are plain byte-offset vluxei32 loads (4*index) in
      place of svld1_gather_index.

   Per-cell frozen form
   --------------------
   The source implementation was tuned per cell and the delivered build froze
   one form per cell, so no switch macro remains in the cells:
     m1: XOR sign form, Estrin polynomial grouping;
     m2: masked-negate sign form, Estrin polynomial grouping;
     m4: XOR sign form, Horner (five chained FTMAD) grouping;
     m8: masked-negate sign form, Horner (five chained FTMAD) grouping.
   Both polynomial groupings evaluate c0 + c1*r2 + c2*r2^2 + c3*r2^3 +
   c4*r2^4 in binary32 with the same coefficient rows.

   Constant data
   -------------
   The four 16-entry tables are the fallback 2/pi expansion, verbatim from
   sysdeps/aarch64/fpu/sve/sv_trigf_fallback.h (trigf_fallback_data).  Row i
   uses q = i - 3 and holds a four-term binary32 expansion of
   frac((2/pi) * 2^(8*q)), biased into [0.5, 1.5).  The tables are defined in
   ../common/arm_sve/arm_sve-cosf-tables.c and declared below.  */

#ifndef ARM_SVE_H
#define ARM_SVE_H 1

extern const float arm_sve_cosf_tab_d0[16];
extern const float arm_sve_cosf_tab_d1[16];
extern const float arm_sve_cosf_tab_d2[16];
extern const float arm_sve_cosf_tab_d3[16];

#endif /* ARM_SVE_H */
