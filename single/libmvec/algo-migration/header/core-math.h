/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2022-2023 Alexei Sibidanov */
/* Derived from CORE-MATH src/binary32/cos/cosf.c, commit f6c0c3704b636e511e896beb638288218a8d2425 */
/* Full license text: see ../LICENSES.md */

#include <stdint.h>

/*
   CORE-MATH cr_cosf(): constant-table declarations of the RVV port, LMUL
   m1/m2/m4/m8 VLA nomask cells.

   Source: CORE-MATH src/binary32/cos/cosf.c, commit
   f6c0c3704b636e511e896beb638288218a8d2425 (2026-11 reference snapshot kept
   under .dsh/libmvec-ref/core-math).  Copyright (c) 2022-2023 Alexei
   Sibidanov.  See ../LICENSES.md for the licence and provenance record.

   core_math_cosf_ba/core_math_cosf_bb are the pi/16 range-reduction
   coefficients, core_math_cosf_tb is cos(i*pi/16) for i = 0..31, and
   core_math_cosf_st is the hard-wired special-argument table of the
   reference as_cosf_database() (the (arg, rh, rl) triples whose rounded
   result cannot be produced by the generic path); the scalar
   difficult-argument path (cm_as_cosf_big), the small-path fallback and the
   vector body of every cell read them.  All tables are defined once, in
   ../common/core-math/core-math-cosf-tables.c, and are shared by the four
   cell translation units through the declarations below. */

typedef struct
{
  union { float arg; uint32_t uarg; };
  float rh;
  float rl;
} core_math_cosf_special;

extern const double core_math_cosf_ba[4];
extern const double core_math_cosf_bb[4];
/* cos(i*pi/16) for i = 0..31 */
extern const double core_math_cosf_tb[32];
/* reference as_cosf_database() special-argument table, 5 entries */
extern const core_math_cosf_special core_math_cosf_st[5];
