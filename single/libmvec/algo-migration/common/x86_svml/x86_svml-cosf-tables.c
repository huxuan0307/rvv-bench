/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2014-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/x86_64/fpu/svml_s_trig_data.S (the __svml_s_trig_data table) */
/* Full license text: see ../../LICENSES.md  (LGPL-2.1-or-later: ../../COPYING.LIB) */

/* Shared constant table of the x86_svml cosf cells; the only translation unit of
   this candidate that holds data instead of code.  It is compiled once as a
   support object and archived in front of the cell objects, so the four cells
   share one copy instead of carrying a private static copy each.

   The symbol carries the <source>_cosf_ prefix so it cannot collide with another
   source's table when the candidate archives are merged into libmvec.  */

#include <stdint.h>

/* 2/Pi in 224-bit fixed point, least significant limb first; the Payne-Hanek
   reduction of the cold path in cosf/x86_svml-cosf_m<LMUL>.c consumes it
   (source: svml_s_trig_data.S).

   floor (2/Pi * 2^224) =
   0xa2f9836e4e441529fc2757d1f534ddc0db6295993c439041fe5163ab... */
const uint32_t x86_svml_cosf_two_over_pi_bits[7] = {
  UINT32_C (0xfe5163ab), UINT32_C (0x3c439041), UINT32_C (0xdb629599),
  UINT32_C (0xf534ddc0), UINT32_C (0xfc2757d1), UINT32_C (0x4e441529),
  UINT32_C (0xa2f9836e)
};
