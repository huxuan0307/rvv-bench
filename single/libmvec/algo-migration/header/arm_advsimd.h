/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from glibc sysdeps/aarch64/fpu/advsimd/cosf.c and sysdeps/aarch64/fpu/advsimd/v_trigf_fallback.h, glibc revision 083fdd7664c8b5ffba0e24d3e099ab26f8611829. */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* arm_advsimd cosf: provenance, algorithm notes and the source's constant
   tables (declared here, defined in common/), shared by the LMUL1/2/4/8
   scalable-vector-length unmasked cells.
   Each cell defines exactly one symbol, _ZGV<L>Nxv_cosf, and gets the tables
   from here; every other name it uses is defined in the cell itself.

   Algorithm, coefficients and table data are taken from
     glibc/sysdeps/aarch64/fpu/advsimd/cosf.c             (fast domain)
     glibc/sysdeps/aarch64/fpu/advsimd/v_trigf_fallback.h (special domain)

   Structure kept from the source (this is a port, not a new algorithm):

     fast domain  |x| < 0x1p20
       n   = rint (0.5 + x * inv_pi)              (quadrant index + 1/2)
       odd = (n & 1) << 31                        (cos (x) = (-1)^n sin (r))
       r   = x - n*pi_1 - n*pi_2 - n*pi_3         (three-step split reduction)
       y   = c0 + r^2*(c1 + r^2*(c2 + r^2*c3)),  y = r + r^3*y   (= sin (r))
       result = y ^ odd
     special domain |x| >= 0x1p20
       Payne-Hanek style reduction against 4/pi with a 16-row double-float
       table, octant table lookup of { sin (k*pi/4), cos (k*pi/4) },
       double-float sin/cos evaluation and angle-addition reconstruction:
       cos (x) = cos_k*cosm1 (r) - sin_k*sin (r) + cos_k.

   The source reports a maximum observed error of 1.31 + 0.5 ULP for
   |x| < 0x1p20 and 1.43 + 0.5 ULP over the special domain.  Those figures
   belong to the AArch64 implementation; RVV values are measured separately.

   RVV 1.0 port notes
   ------------------
   * One instantiation per LMUL: each cell is one self-contained translation
     unit that defines its own static helpers, so no cell references another
     cell's symbol.
   * AdvSIMD element-wise ops map one-to-one onto RVV element-wise ops.  The
     three structural rewrites are the source's per-lane table / lane
     extraction idioms:
       - vld1q_f32 (&d->inv_pi) followed by vfmaq_laneq_f32 (... pi_vals, i)
         becomes a scalar operand (vfmadd.vf / vfmacc.vf) or a scalar
         broadcast.  Operands and order of roundings are unchanged, only the
         constant transport.
       - the lane transposes of load_datablock and sin_cos_lookup become
         indexed gathers (vluxei32).  The source loads four table rows and
         transposes them so that lane i of term k holds row (idx_i & 15),
         term k; gathering element (idx_i & 15)*4 + k produces those lanes
         directly, without the transpose network.
       - vbslq_f32 (mask, a, b) is a per-BIT select on AArch64.  Where the
         mask argument is a comparison result both readings agree and
         vmerge.vvm is used; the one place where the source relies on the
         bitwise reading (folding sign (x) into the rebuilt exponent) is
         reproduced with an explicit integer and/or sequence, flagged in the
         cell.
   * rint (x) in the fast domain: vrndaq_f32 is FRINTA (ties away from zero),
     which RVV lacks.  vfcvt.x.f.v + vfcvt.f.x.v rounds to the current frm
     (RNE).  Both keep the reduced range: a tie happens only when x*inv_pi is
     an exact integer, and then the two candidate n differ by one, so r is
     +-pi/2 either way and the flipped parity cancels in y ^ odd.  The
     reduction identity holds for any integer n, so |r| <= pi/2 is preserved.
   * vcvtq_s32_f32 (FCVTZS) only ever converts the FRINTA result, which is
     already integral, so the port uses plain vfcvt.x.f.v at the current frm
     and gets the same bits under any rounding mode.
   * frm: the source uses vfmaq/vmulq/vfmsq, which all round according to
     FPCR.RMode, so it inherits the caller's mode exactly as this port
     inherits frm.  No rounding mode is installed or restored here on
     purpose - that is an ABI-wrapper item, not part of the source algorithm.
   * v_any_u32 (cmp) becomes vfirst.v.m: the special domain is entered only
     when some lane needs it, and its cold tail keeps the source's NOINLINE
     split (the fallback is inlined into that cold function only).
   * Inactive lanes: the cells are VLA nomask cells, where vl is VLMAX and
     every lane is active.  The gathers index arm_advsimd_cosf_four_over_pi by
     (row & 15)*4 + k and arm_advsimd_cosf_sincos_k_pi_over_4 by (k & 7)*2 + {0,1}, exactly
     as the source masks its indices, so no lane can address past the tables
     even for the lanes the fallback discards.
   * Entry shape and polynomial form are fixed per cell and were chosen by
     measurement, not by a switch: LMUL1/2/4 keep the single-function entry
     (hot body inlined, only the cold tail out of line) and the Estrin
     polynomial; LMUL8 uses the split entry and the Horner polynomial.  Each
     cell's own comment records the measured reason.  */

/* Constant tables
   ---------------
   Both tables are defined once, in
   ../common/arm_advsimd/arm_advsimd-cosf-tables.c, and only declared here, so
   the four cells share one read-only copy instead of carrying a static copy
   each.  The symbol prefix is the source's, so the tables cannot collide with
   another source's once the archive is merged into libmvec.

   FOUR_OVER_PI[16][4], flattened row-major: row i holds a 4-term binary32
   expansion of frac ((4/pi) * 2^(8*q)) for q = i - 3.  Flattening the rows is
   what lets the indexed gather reproduce the source's transposed load.

   SINCOS_K_PI_OVER_4[8][2], flattened: { sin (k*pi/4), cos (k*pi/4) }, k < 8.  */

#ifndef AM_ADVSIMD_COSF_TABLES_H
#define AM_ADVSIMD_COSF_TABLES_H

extern const float arm_advsimd_cosf_four_over_pi[64];
extern const float arm_advsimd_cosf_sincos_k_pi_over_4[16];

#endif /* AM_ADVSIMD_COSF_TABLES_H */
