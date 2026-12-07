/* SPDX-License-Identifier: BSL-1.0 */
/* Copyright (C) 2010-2025 Naoki Shibata and contributors */
/* Constant table shared by the four sleef_1ulp logf cells.  Migrated from
   SLEEF src/libm/sleefsimdsp.c xlogf_u1 at commit
   7623d6cfa2712462880fa63a4d0f0b5f775d1a83.  Full licence text:
   ../../COPYING.BSL-1.0 (byte-identical to the frozen upstream
   LICENSE.txt). */

/* Pure data: no code, no state, no floating-point operations at run time.
   The four cells read the entries through the extern declaration in
   ../header/sleef_1ulp-logf.h; every value is the exact f32 the upstream
   statement uses.  The upstream decimal spellings are kept in the comments
   next to the bit-exact hexadecimal literal. */

#include "../../header/sleef_1ulp-logf.h"

const float sleef_1ulp_logf_c[SLEEF_1ULP_LOGF_CONST_COUNT] = {
  /* t = +0.3027294874e+0f */
  0x1.35feb8p-2f,
  /* +0.3996108174e+0f */
  0x1.993394p-2f,
  /* +0.6666694880e+0f */
  0x1.5555b4p-1f,
  /* 0.69314718246459960938f, the high word of ln 2 */
  0x1.62e430p-1f,
  /* -1.904654323148236017e-09f, the low word of ln 2 */
  -0x1.05c610p-29f,
  /* vcast_vf_f(1.0f/0.75f): kept for the upstream statement map only, the
     exponent reduction is evaluated from the bit pattern (see the header) */
  0x1.555556p+0f,
  /* (float)(INT64_C(1) << 32) * (float)(INT64_C(1) << 32), i.e. 2^64 */
  0x1p64f,
  /* vcast_vf_f(2) used by dfscale(x, 2) */
  0x1p1f,
  /* vcast_vf_f(1) */
  0x1p0f,
  /* vcast_vf_f(-1) */
  -0x1p0f,
};
