/* SPDX-License-Identifier: Apache-2.0 AND BSD-3-Clause */
/* Copyright (C) 2020 Google LLC */
/* Derived from google/highway @ c7e9bed0ac0506357007d52d2eae0f3880ab19d6, hwy/contrib/math/math-inl.h */
/* Full license text: see ../../LICENSES.md */

/* highway cosf: the 2/pi constant table used by the Payne-Hanek full-range
   reduction of the four scalable-VLA unmasked RVV cells
   cosf/highway-cosf_m{1,2,4,8}.c.  Pure data, no code: the candidate archive
   builder compiles this file once as the per-source support object and stores
   it before the four entry objects, so the four cells share one copy.

   The upstream algorithm (the algorithm notes are at the top of every cell)
   needs floor(2/pi * 2^320) for every lane with |x| >= 39000: hwy_cosf_large
   evaluates x * 2/pi exactly as the six-limb product mantissa(x) * (2/pi)_320.
   The value below was computed with 220 decimal digits and cross-checked at
   440 digits, so the truncation error of the stored constant is below 2^-320.

   The symbol carries the highway_cosf_ prefix so the table cannot collide with
   another source's tables once the per-source archives are merged into one
   libmvec. */

#include <stdint.h>

/* floor(2/pi * 2^320), five 64-bit limbs, least significant limb first. */
const uint64_t highway_cosf_two_over_pi[5] = {
  UINT64_C(0xb7246e3a424dd2e0),
  UINT64_C(0xfe5163abdebbc561),
  UINT64_C(0xdb6295993c439041),
  UINT64_C(0xfc2757d1f534ddc0),
  UINT64_C(0xa2f9836e4e441529)
};
