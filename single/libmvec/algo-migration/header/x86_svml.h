/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2014-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/x86_64/fpu/multiarch/svml_s_cosf{4,8,16}_core_{sse4,avx2,avx512}.S and sysdeps/x86_64/fpu/svml_s_trig_data.S */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* Provenance and the shared constant table of the x86_svml cosf cells; every
   cosf/x86_svml-cosf_m*.c includes this file.  One translation unit and one
   public symbol per cell: _ZGV{1,2,4,8}Nxv_cosf.

   x86-64 SVML assembly kernel -> RVV intrinsics.
   Source algorithm: GNU libc sysdeps/x86_64/fpu/multiarch/
     svml_s_cosf4_core_sse4.S (SSE4, 4 lanes),
     svml_s_cosf8_core_avx2.S (AVX2, 8 lanes),
     svml_s_cosf16_core_avx512.S (AVX-512F, 16 lanes),
     svml_s_trig_data.S (constants);
   the FMA path of the AVX2/AVX-512 kernels (three part PI and the *_FMA
   polynomial coefficients) is the sequence the cells keep.  The ifunc
   dispatchers svml_s_cosf{4,8,16}_core.c are x86 specific and are not
   migrated.

   The algorithm description, the migration notes, the per-cell entry
   structure and the self-contained Payne-Hanek cold path that replaces the
   scalar cosf calls are in the cell implementation itself
   (cosf/x86_svml-cosf_m<LMUL>.c); this header carries the provenance notes
   and the declaration of the source's 2/Pi constant table, which is defined
   in common/x86_svml/x86_svml-cosf-tables.c.  */

#ifndef SVML_COSF_TABLES_H
#define SVML_COSF_TABLES_H

#include <stddef.h>
#include <stdint.h>
#include <riscv_vector.h>

/* 2/Pi in 224-bit fixed point, least significant limb first; the Payne-Hanek
   reduction of the cold path consumes it (source: svml_s_trig_data.S).  The
   definition is in common/x86_svml/x86_svml-cosf-tables.c so the four cells
   share one copy.  */
extern const uint32_t x86_svml_cosf_two_over_pi_bits[7];

#endif /* SVML_COSF_TABLES_H */
