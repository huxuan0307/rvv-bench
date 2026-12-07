/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2017-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/ieee754/flt-32/e_logf_data.c */
/* Full license text: see ../../LICENSES.md  (LGPL-2.1-or-later: ../../COPYING.LIB) */

/* glibc flt-32 logf constant table: __logf_data of
   sysdeps/ieee754/flt-32/e_logf_data.c at the frozen upstream commit.

     member   | value                      | meaning
     ---------+----------------------------+-------------------------------
     tab[16]  | {invc, logc} per entry     | 1/c and log(c) for the 16
              |                            | subintervals of [OFF,2*OFF)
     ln2      | 0x1.62e42fefa39efp-1       | log(2)
     poly[3]  | A[0], A[1], A[2]           | log1p polynomial coefficients

   The table has 表项数 = 16 entries and 常量个数 = 3 polynomial constants,
   matching the header declaration.  Every initialiser is the full 53-bit
   double literal of e_logf_data.c, so the table can be diffed one entry at a
   time against upstream; nothing is rounded, scaled or re-associated.  The
   array is const, is never written, and does not depend on frm.  */

#include "../../header/glibc-logf.h"

/* The binary32 working set of the compensated evaluation is derived here from
   the very same upstream literals, so that nothing is hand-rounded and the two
   representations cannot drift apart:
     _F32_HI (x) = binary32 rounding of x
     _F32_LO (x) = binary32 rounding of the exact residual x - _F32_HI (x)
   hi + lo therefore reproduces the upstream constant to about 49 significant
   bits, which is the precision the compensated binary32 kernel needs (see the
   precision budget in ../../header/glibc-logf.h).  The evaluation of these
   initialisers happens at translation time in the host's binary64 arithmetic;
   no cell executes a binary64 operation.  The binary64 members above stay
   verbatim so the table can still be diffed against e_logf_data.c.  */
#define LOGF_F32_HI(x) ((float) (x))
#define LOGF_F32_LO(x) ((float) ((x) - (double) LOGF_F32_HI (x)))
#define LOGF_TABF(invc, logc)                                          \
  {                                                                    \
    LOGF_F32_HI (invc), LOGF_F32_LO (invc),                            \
    LOGF_F32_HI (logc), LOGF_F32_LO (logc)                             \
  }

const struct glibc_logf_data glibc_logf_data = {
  .tab = {
    { 0x1.661ec79f8f3bep+0, -0x1.57bf7808caadep-2 },
    { 0x1.571ed4aaf883dp+0, -0x1.2bef0a7c06ddbp-2 },
    { 0x1.49539f0f010bp+0, -0x1.01eae7f513a67p-2 },
    { 0x1.3c995b0b80385p+0, -0x1.b31d8a68224e9p-3 },
    { 0x1.30d190c8864a5p+0, -0x1.6574f0ac07758p-3 },
    { 0x1.25e227b0b8eap+0, -0x1.1aa2bc79c81p-3 },
    { 0x1.1bb4a4a1a343fp+0, -0x1.a4e76ce8c0e5ep-4 },
    { 0x1.12358f08ae5bap+0, -0x1.1973c5a611cccp-4 },
    { 0x1.0953f419900a7p+0, -0x1.252f438e10c1ep-5 },
    { 0x1p+0, 0x0p+0 },
    { 0x1.e608cfd9a47acp-1, 0x1.aa5aa5df25984p-5 },
    { 0x1.ca4b31f026aap-1, 0x1.c5e53aa362eb4p-4 },
    { 0x1.b2036576afce6p-1, 0x1.526e57720db08p-3 },
    { 0x1.9c2d163a1aa2dp-1, 0x1.bc2860d22477p-3 },
    { 0x1.886e6037841edp-1, 0x1.1058bc8a07ee1p-2 },
    { 0x1.767dcf5534862p-1, 0x1.4043057b6ee09p-2 },
  },
  .ln2 = 0x1.62e42fefa39efp-1,
  .poly = {
    -0x1.00ea348b88334p-2, 0x1.5575b0be00b6ap-2, -0x1.ffffef20a4123p-2,
  },
  .tabf = {
    LOGF_TABF (0x1.661ec79f8f3bep+0, -0x1.57bf7808caadep-2),
    LOGF_TABF (0x1.571ed4aaf883dp+0, -0x1.2bef0a7c06ddbp-2),
    LOGF_TABF (0x1.49539f0f010bp+0, -0x1.01eae7f513a67p-2),
    LOGF_TABF (0x1.3c995b0b80385p+0, -0x1.b31d8a68224e9p-3),
    LOGF_TABF (0x1.30d190c8864a5p+0, -0x1.6574f0ac07758p-3),
    LOGF_TABF (0x1.25e227b0b8eap+0, -0x1.1aa2bc79c81p-3),
    LOGF_TABF (0x1.1bb4a4a1a343fp+0, -0x1.a4e76ce8c0e5ep-4),
    LOGF_TABF (0x1.12358f08ae5bap+0, -0x1.1973c5a611cccp-4),
    LOGF_TABF (0x1.0953f419900a7p+0, -0x1.252f438e10c1ep-5),
    LOGF_TABF (0x1p+0, 0x0p+0),
    LOGF_TABF (0x1.e608cfd9a47acp-1, 0x1.aa5aa5df25984p-5),
    LOGF_TABF (0x1.ca4b31f026aap-1, 0x1.c5e53aa362eb4p-4),
    LOGF_TABF (0x1.b2036576afce6p-1, 0x1.526e57720db08p-3),
    LOGF_TABF (0x1.9c2d163a1aa2dp-1, 0x1.bc2860d22477p-3),
    LOGF_TABF (0x1.886e6037841edp-1, 0x1.1058bc8a07ee1p-2),
    LOGF_TABF (0x1.767dcf5534862p-1, 0x1.4043057b6ee09p-2),
  },
  .ln2_hi = LOGF_F32_HI (0x1.62e42fefa39efp-1),
  .ln2_lo = LOGF_F32_LO (0x1.62e42fefa39efp-1),
  .poly_f32 = {
    LOGF_F32_HI (-0x1.00ea348b88334p-2),
    LOGF_F32_HI (0x1.5575b0be00b6ap-2),
    LOGF_F32_HI (-0x1.ffffef20a4123p-2),
  },
};

#undef LOGF_TABF
#undef LOGF_F32_LO
#undef LOGF_F32_HI
