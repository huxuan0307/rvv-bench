/* SPDX-License-Identifier: Apache-2.0 AND BSD-3-Clause */
/* Copyright (C) 2020 Google LLC */
/* Derived from google/highway @ c7e9bed0ac0506357007d52d2eae0f3880ab19d6, hwy/contrib/math/math-inl.h */
/* Full license text: see ../LICENSES.md */

/* highway cosf: the shared constant data of the four scalable-VLA unmasked RVV
   cells cosf/highway-cosf_m{1,2,4,8}.c.

   The table is defined once in common/highway/highway-cosf-tables.c and
   compiled into the per-source support object; this header only declares it,
   so the four cells share one copy instead of each carrying a static copy.

   The upstream algorithm (the algorithm notes are at the top of every cell)
   reduces every lane with |x| >= 39000 through a Payne-Hanek step that needs
   floor(2/pi * 2^320) as five 64-bit limbs, least significant limb first.  The
   value was computed with 220 decimal digits and cross-checked at 440 digits,
   so the truncation error is below 2^-320. */

#ifndef LIBMVALGO_HEADER_HIGHWAY_H_
#define LIBMVALGO_HEADER_HIGHWAY_H_

#include <stdint.h>

/* 2/pi, 320 fractional bits, least significant limb first; the length is five
   (HWY_PH_LIMBS in every cell). */
extern const uint64_t highway_cosf_two_over_pi[5];

#endif /* LIBMVALGO_HEADER_HIGHWAY_H_ */
