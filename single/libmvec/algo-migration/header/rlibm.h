/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2024 Sehyeok Park, Mridul Aanjaneya, and Santosh Nagarakatte, Rutgers Architecture and Programming Languages (RAPL) Group */
/* Derived from The RLIBM Project libm/cosf.c and libm/pi.h, commit a3673fda569a10a86333bf64041aad6fa8d26e96 */
/* Full license text: see ../LICENSES.md */

/* rlibm cosf -- licence, provenance and algorithm notes plus the declaration
   of the source's pure constant data table, shared by the four per-cell
   implementations in ../cosf/rlibm-cosf_m{1,2,4,8}.c (the LMUL1/2/4/8
   VLA-nomask cells; each cell carries its own macro block, its ABI entry and
   the algorithm body and includes this header).

   Algorithm: .dsh/libmvec-ref/rlibm @ a3673fda569a10a86333bf64041aad6fa8d26e96
              libm/cosf.c  rlibm_cosf() by Sehyeok Park, Mridul Aanjaneya and
              Santosh Nagarakatte (Rutgers RAPL group), MIT licensed -- the
              copyright notice is the second line of this file;
              libm/pi.h    sinpiMBy256TwoPi[512].
   The vector layout, the f64 widening strategy, the range dispatch, the
   multi-word reduction and the single final narrowing are described in each
   per-cell implementation; the provenance summary is ../LICENSES.md.

   This header holds no code and no per-cell macros -- only the notes above
   and the constant table declaration below; the data itself lives in
   ../common/rlibm/rlibm-cosf-tables.c.  Symbol contract of the cells:
   _ZGV<N>Nxv_cosf (vfloat32m<N>_t -> vfloat32m<N>_t), riscv_vector_cc, active
   VL = VLMAX.  Correctly rounded float32 cos in the caller's rounding mode
   (the body computes in double under RNE and narrows once with the caller's
   frm). */

#ifndef RLIBM_H
#define RLIBM_H

/* The source's own pure constant data table, declared here and defined once in
   ../common/rlibm/rlibm-cosf-tables.c so that the four per-cell
   implementations share one copy:
   sin(k * pi / 256), k = 0..511 -- libm/pi.h, MIT (see the notes above).
   Data only: no code, no macros, no per-LMUL state.  */
extern const double rlibm_cosf_table[512];

#endif /* RLIBM_H */
