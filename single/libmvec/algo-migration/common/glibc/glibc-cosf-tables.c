/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2018-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/ieee754/flt-32/s_sincosf_data.c */
/* Full license text: see ../../LICENSES.md  (LGPL-2.1-or-later: ../../COPYING.LIB) */

/* glibc flt-32 cosf constant table: the reduction constants and the sine and
   cosine polynomial coefficients of sysdeps/ieee754/flt-32/sincosf_poly.h, as
   initialised by s_sincosf_data.c at its TOINT_INTRINSICS == 0 arm (the
   RISC-V generic configuration).

   Only entry 0 of the upstream __sincosf_table[2] is kept, and of entry 0
   only the fields a cosf cell reads:

     member  | value                 | meaning
     --------+-----------------------+-------------------------------------
     hpi_inv | 0x1.45F306DC9C883p+23 | (2/pi)*2^24, the step n = rint(y*.)
     hpi     | 0x1.921FB54442D18p0   | pi/2, subtracted as one fused op
     c0..c4  | see below             | cosine polynomial of sinf_poly()
     s1..s3  | see below             | sine polynomial of sinf_poly()

   Two things upstream carries are deliberately dropped, because no kernel
   reads them: glibc's sign[4] = { 1.0, -1.0, -1.0, 1.0 } (the kernels derive
   the quadrant signs from the integer n with exact bit negations) and entry 1
   of __sincosf_table, which is entry 0 with c0..c4 negated ("the 2nd entry
   computes -cos (x) rather than cos (x) to get negation for free"); the
   kernels read entry 0 and negate the rounded cosine result when (n & 2).

   Nothing is rounded, scaled or re-associated: every initialiser is the full
   53-bit double literal of the glibc source, so the members can be diffed one
   by one against s_sincosf_data.c.  The table is pure data, is never written,
   and has no dependency on the frm. */

#include "../../header/glibc.h"

const struct glibc_cosf_data glibc_cosf_data = {
  0x1.45F306DC9C883p+23,      /* hpi_inv */
  0x1.921FB54442D18p0,        /* hpi */
  0x1p0,                      /* c0 */
  -0x1.ffffffd0c621cp-2,      /* c1 */
  0x1.55553e1068f19p-5,       /* c2 */
  -0x1.6c087e89a359dp-10,     /* c3 */
  0x1.99343027bf8c3p-16,      /* c4 */
  -0x1.555545995a603p-3,      /* s1 */
  0x1.1107605230bc4p-7,       /* s2 */
  -0x1.994eb3774cf24p-13      /* s3 */
};
