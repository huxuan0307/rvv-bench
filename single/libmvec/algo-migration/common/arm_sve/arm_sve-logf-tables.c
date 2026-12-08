/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/aarch64/fpu/sve/logf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* arm_sve logf: the upstream struct data of
   sysdeps/aarch64/fpu/sve/logf.c at the frozen stage-1 commit.
   All members are const and independent of frm / VL, so the four cells can
   share them without sharing any code.  Literals are copied from the source
   without re-rounding; lower keeps the upstream expression, so the wraparound
   that the unsigned special test relies on is the same value.

   Table / constant registration for the header check: 表项数 = 4 (the quad
   p_0135 that the source loads as one quad-word, used with MLA lane forms),
   常量数 = 13 (the 13 values of the upstream data block).  */

#include "../../header/arm_sve-logf.h"

/* The quad svld1rq (&d->c0) loads: p_0135[0] = c0, [1] = c1, [2] = c3,
   [3] = c5.  The source reorders the coefficients so that these four can be
   loaded together and used with the _lane form of MLA.  */
const float arm_sve_logf_p0135[4] = {
  -0x1.3e737cp-3f,  /* c0  */
  0x1.5a9aa2p-3f,   /* c1  */
  0x1.961348p-3f,   /* c3  */
  0x1.555d7cp-2f,   /* c5  */
};

/* Remaining members of the upstream data block.  */
const float arm_sve_logf_c2 = -0x1.4f9934p-3f;
const float arm_sve_logf_c4 = -0x1.00187cp-2f;
const float arm_sve_logf_c6 = -0x1.ffffc8p-2f;
const float arm_sve_logf_ln2 = 0x1.62e43p-1f;
const float arm_sve_logf_ln2_23 = -0x1.fe2804p+3f;  /* ln (2) * 23  */
const float arm_sve_logf_two_2_23 = 0x1p23f;        /* 2^23  */

/* Bit masks (uint32_t in the upstream struct data).  */
const uint32_t arm_sve_logf_off = 0x3f2aaaab;
/* Lower bound is the smallest positive normal float 0x00800000.  Subnormals
   are detected after OFF has been subtracted, so the bound is
   0x00800000 - OFF, which wraps around; keep the upstream expression.  */
const uint32_t arm_sve_logf_lower = 0x00800000 - 0x3f2aaaab;
const uint32_t arm_sve_logf_thresh = 0x7f000000;  /* asuint (inf) - 0x00800000 */
