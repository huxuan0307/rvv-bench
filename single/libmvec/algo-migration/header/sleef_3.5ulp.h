/* SPDX-License-Identifier: BSL-1.0 */
/* Copyright (C) 2010-2025 Naoki Shibata and contributors */
/* Derived from SLEEF src/libm/sleefsimdsp.c, src/common/misc.h, src/common/df.h, src/arch/helperrvv.h, src/libm/rempitab.c @ 7623d6cfa2712462880fa63a4d0f0b5f775d1a83 */
/* Full license text: see ../LICENSES.md */

/* SLEEF f32 cosine (upstream accuracy label u35) -- RVV scalable-vector (VLA)
   no-mask source.

   Layout of this source: one self-contained translation unit per LMUL grid,
   cosf/sleef_3.5ulp-cosf_m{1,2,4,8}.c, plus one pure-data translation unit,
   common/sleef_3.5ulp/sleef_3.5ulp-cosf-tables.c.  A cell file holds the whole
   implementation (types, constants, SLEEF helper mapping, range reduction,
   polynomial and its public entry) and defines exactly one global symbol,
   _ZGV{L}Nxv_cosf.  Nothing is shared between cells at compile time, so there is
   no implementation header: this file carries only the provenance notes, the
   algorithm notes and the declaration of the constant table the four cells
   read.

   UPSTREAM SOURCE: SLEEF commit 7623d6cfa2712462880fa63a4d0f0b5f775d1a83,
   src/libm/sleefsimdsp.c (xcosf and the reducef helpers), src/common/misc.h
   (constants), src/common/df.h (double-float pair arithmetic) and
   src/arch/helperrvv.h (RVV helper mapping), built with ENABLE_FMA_SP, i.e.
   vmla is a fused multiply-add.

   STRUCTURAL DIFFERENCES FROM THE UPSTREAM RVV CELL:

   1. Double-float ("df") values are carried as two ordinary vectors of the
      cell's own LMUL (hi, lo) instead of upstream's vfloat2, which packs both
      halves into one double-LMUL register group.  At equal error this is two
      vfloat32mL registers instead of one vfloat32m2L group: the same lane
      count, but no LMUL=8 cell is pushed into an unsupported LMUL=16, and the
      reduction keeps its vector length.
   2. Precision: the polynomial and the pi/2 split constants are the single
      precision ones from SLEEF src/common/misc.h; the implementation is
      error-identical to upstream's f32 xcosf for every input, including the
      |x| >= 39000 Payne-Hanek tier.
   3. Rounding mode: the only rounding-mode-sensitive instruction is the f->i
      conversion of the quadrant count.  RVV has no static round-to-nearest-even
      encoding for vfcvt.x.f.v, so each entry writes the frm CSR around the body
      and only when the caller's frm is not already RNE.

   ACCURACY LABEL: "u35" (3.5 ULP) is the upstream claim for this algorithm; it
   is not re-derived here.  The measured error of the delivered cells is
   recorded in the task's accuracy evidence, and it is what the cells are
   accepted against.

   CONSTANT TABLE: the SLEEF remove-pi table is defined once in
   common/sleef_3.5ulp/sleef_3.5ulp-cosf-tables.c as
   sleef_35ulp_cosf_rempitabsp and declared below.  The symbol is prefixed with
   the source name so that merging several sources into one libmvec cannot
   collide; the '.' of the source name is not a valid C identifier character,
   hence the '_' in "sleef_35ulp". */

/* SLEEF remove-pi table for single precision, copied verbatim (bit-exact hex
   float literals) from SLEEF src/libm/rempitab.c (Sleef_rempitabsp), source
   commit 7623d6cfa2712462880fa63a4d0f0b5f775d1a83.

   Layout: 4 consecutive floats per exponent bucket (see SLEEF
   src/gencoef/mkrempitab.c); consumed by the |x| >= 39000 reduction path.
   */

#ifndef SLEEF_35ULP_COSF_TABLES_H
#define SLEEF_35ULP_COSF_TABLES_H

extern const float sleef_35ulp_cosf_rempitabsp[416];

#endif /* SLEEF_35ULP_COSF_TABLES_H */
