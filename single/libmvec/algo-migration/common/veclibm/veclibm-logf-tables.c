/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2023-2025 Rivos Inc. */
/* Derived from veclibm include/rvvlm_logD.inc.h (F_VER2, RVVLM_LOGD_ATANH) */
/* Full license text: see ../LICENSES.md  (MIT) */

/* The constant working set shared by the four veclibm logf cells.

   Upstream F_VER2 evaluates log(vx) = n*log(2) + r + r^3 P(r^2) with r the
   reduced 2 atanh argument, so the only data it needs are the six
   coefficients of P, one further series coefficient that the binary64 code
   folds in through the r^6 term, and log(2) itself.  This migration keeps the
   same values in binary32: every number below is the binary32 rounding of the
   upstream binary64 literal, quoted in the comment beside it, in the upstream
   series order (poly_left then poly_right, rvvlm_logD.inc.h:225-236), so the
   polynomial is the upstream series truncated after s^6 and nothing is
   re-fitted.

   No lookup table is needed: 表项数 = 0.  The F_VER1 table variant of the
   same upstream file and the log2/log10 instantiations are out of scope.

   The table is read-only, frm-independent and shared; the four cells contain
   no constant of their own.  */

#include "../../header/veclibm-logf.h"

const struct veclibm_logf_data veclibm_logf_data = {
  /* log(2) as a hi/lo pair: hi is the binary32 rounding, lo the binary32
     rounding of the exact residual, so ln2_hi + ln2_lo carries log(2) to
     about 49 significant bits.  */
  .ln2_hi = 0x1.62e430p-1f,
  .ln2_lo = -0x1.05c610p-29f,
  .poly = {
    0x1.555556p-4f,   /* 1/12   = 0x1.5555555555594p-4  */
    0x1.99999ap-7f,   /* 1/80   = 0x1.999999997f6b6p-7  */
    0x1.24924ap-9f,   /* 1/448  = 0x1.2492494248a48p-9  */
    0x1.c71c52p-12f,  /*         0x1.c71c51c73bb7fp-12 */
    0x1.74664cp-14f,  /*         0x1.74664bed42062p-14 */
    0x1.39a072p-16f,  /*         0x1.39a071f83b771p-16 */
    0x1.2f1238p-18f,  /*         0x1.2f123764244dfp-18 */
  },
};
