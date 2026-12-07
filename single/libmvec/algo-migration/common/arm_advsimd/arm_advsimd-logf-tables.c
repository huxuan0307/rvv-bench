/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/aarch64/fpu/advsimd/logf.c */
/* Full license text: see ../../LICENSES.md  (LGPL-2.1-or-later: ../../COPYING.LIB) */

/* Shared constant table of the arm_advsimd logf cells; the only translation
   unit of this candidate that holds data instead of code.  It is compiled once
   as a support object and archived in front of the cell objects, so the four
   cells share one copy instead of carrying a private static copy each.

   The symbols carry the arm_advsimd_logf_ prefix so they cannot collide with
   another source's table when the candidate archives are merged into libmvec.

   Table order follows the upstream read order of logf.c, not the declaration
   order of its struct: inline_logf loads c1,c3,c5,c0 as one vector and indexes
   it by lane (:57, :64-:67), so those four come first, then the four vector
   constants c2,c4,c6,ln2.  All eight values are written as hexadecimal float
   literals: every one of them fits the binary32 significand exactly, so the
   literal is the upstream bit pattern and cannot depend on the active rounding
   mode or on translation-time folding.  */

#include <stdint.h>

const float arm_advsimd_logf_coeff[8] = {
  0x1.5a9aa2p-3f,	/* c1   logf.c:34  3.16631e-1  */
  0x1.961348p-3f,	/* c3   logf.c:36  -2.01935e-1 */
  0x1.555d7cp-2f,	/* c5   logf.c:38  1.33333e-1  */
  -0x1.3e737cp-3f,	/* c0   logf.c:33  -1.55152e-1 */
  -0x1.4f9934p-3f,	/* c2   logf.c:35  -1.63801e-1 */
  -0x1.00187cp-2f,	/* c4   logf.c:37  -2.50023e-1 */
  -0x1.ffffc8p-2f,	/* c6   logf.c:39  -4.99997e-1 */
  0x1.62e43p-1f		/* ln2  logf.c:40  6.93147e-1  */
};

/* The four reduction bit words of logf.c:44-:48.  offset_lower_bound is the
   wrapped 0x00800000 - 0x3f2aaaab = 0xc1555555 stored by the upstream data
   section, so the special test stays the upstream expression
   ((u_off - lower) >= bound).  special_bound is asuint32 (+inf) - 0x00800000;
   mantissa_mask is the significand mask that the fold masks with.  */
const uint32_t arm_advsimd_logf_words[4] = {
  UINT32_C (0x3f2aaaab),	/* off                 0.6666667f  */
  UINT32_C (0xc1555555),	/* offset_lower_bound  0x00800000 - off */
  UINT32_C (0x7f000000),	/* special_bound       asuint32 (inf) - 0x00800000 */
  UINT32_C (0x007fffff)		/* mantissa_mask       binary32 significand */
};
