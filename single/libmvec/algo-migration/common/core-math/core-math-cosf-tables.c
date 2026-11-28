/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2022-2023 Alexei Sibidanov */
/* Derived from CORE-MATH src/binary32/cos/cosf.c, commit f6c0c3704b636e511e896beb638288218a8d2425 */
/* Full license text: see ../../LICENSES.md */

/*
   CORE-MATH cr_cosf(): constant tables shared by the LMUL m1/m2/m4/m8 VLA
   nomask cells of the RVV port.

   Source: CORE-MATH src/binary32/cos/cosf.c, commit
   f6c0c3704b636e511e896beb638288218a8d2425 (2026-11 reference snapshot kept
   under .dsh/libmvec-ref/core-math).  Copyright (c) 2022-2023 Alexei
   Sibidanov.  See ../../LICENSES.md for the licence and provenance record.

   Pure data, no code:
     core_math_cosf_ba / core_math_cosf_bb  pi/16 range-reduction coefficients
     core_math_cosf_tb                      cos(i*pi/16) for i = 0..31
     core_math_cosf_st                      reference as_cosf_database()
                                            special-argument table

   All of them are defined once here so the four cell translation units do not
   each carry a private copy; the symbols are prefixed core_math_cosf_ to keep
   the archive namespace clean.  The type of core_math_cosf_st lives in
   ../../header/core-math.h, which is included below so that this file and the
   four cells agree on one definition instead of two structurally identical
   ones. */

#include "../../header/core-math.h"

const double core_math_cosf_ba[] =
  {0x1.921fb54442d17p-3, -0x1.4abbce6256a39p-10, 0x1.466bc5a518c16p-19, -0x1.32bdc61074ff6p-29};
const double core_math_cosf_bb[] =
  {0x1.3bd3cc9be45dcp-6, -0x1.03c1f081b0833p-14, 0x1.55d3c6fc9ac1fp-24, -0x1.e1d3ff281b40dp-35};
/* cos(i*pi/16) for i = 0..31 */
const double core_math_cosf_tb[] =
  {0x1p+0, 0x1.f6297cff75cbp-1, 0x1.d906bcf328d46p-1, 0x1.a9b66290ea1a3p-1,
   0x1.6a09e667f3bcdp-1, 0x1.1c73b39ae68c8p-1, 0x1.87de2a6aea963p-2, 0x1.8f8b83c69a60bp-3,
   0x0p+0, -0x1.8f8b83c69a60bp-3, -0x1.87de2a6aea963p-2, -0x1.1c73b39ae68c8p-1,
   -0x1.6a09e667f3bcdp-1, -0x1.a9b66290ea1a3p-1, -0x1.d906bcf328d46p-1, -0x1.f6297cff75cbp-1,
   -0x1p+0, -0x1.f6297cff75cbp-1, -0x1.d906bcf328d46p-1, -0x1.a9b66290ea1a3p-1,
   -0x1.6a09e667f3bcdp-1, -0x1.1c73b39ae68c8p-1, -0x1.87de2a6aea963p-2, -0x1.8f8b83c69a60bp-3,
   0x0p+0, 0x1.8f8b83c69a60bp-3, 0x1.87de2a6aea963p-2, 0x1.1c73b39ae68c8p-1,
   0x1.6a09e667f3bcdp-1, 0x1.a9b66290ea1a3p-1, 0x1.d906bcf328d46p-1, 0x1.f6297cff75cbp-1};
/* reference as_cosf_database() special-argument table: (arg, rh, rl) triples
   whose correctly rounded result the generic reduction cannot reproduce */
const core_math_cosf_special core_math_cosf_st[] =
  {{{0x1.2d97c8p+2}, 0x1.99bc5cp-27, -0x1p-52},
   {{0x1.4555p+51}, 0x1.115d7ep-1, -0x1p-26},
   {{0x1.48a858p+54}, 0x1.f48148p-2, 0x1p-27},
   {{0x1.3170fp+63}, 0x1.fe2976p-1, 0x1p-26},
   {{0x1.2b9622p+67}, 0x1.f0285ep-1, -0x1p-26}};
