/* SPDX-License-Identifier: BSD-3-Clause */
/* Copyright (C) 2008-2026 Advanced Micro Devices, Inc. */
/* Output of aocl-libm-ose (amd/aocl-libm-ose @155b5ab00879dd0d4fcf89aa602415ced5546218):
   derived from src/optimized/vec/vrs4_logf.c */
/* Full license text of the source: see ../../LICENSES.md */

/* amd_aocl logf: the source's real polynomial table, one instance shared by
   the four cells logf/amd_aocl-logf_m{1,2,4,8}.c and declared in
   ../header/amd_aocl-logf.h.  Pure constants: no code, no state, nothing a
   cell could modify, and no cell-specific variant of it exists.

   The table is v_logf_data.poly of src/optimized/vec/vrs4_logf.c:59-86 taken
   at VRS4_LOGF_POLY_DEGREE == 10; coefficient k is the coefficient of x^k in
   log(1+x), evaluated by POLY_EVAL_10 of include/libm/poly-vec.h:227.  Entries
   0..10 are the ones that evaluation reads.  Entry 11 is the reserved slot of
   VRS4_LOGF_MAX_POLY_SIZE = 12 and is kept so the array has the source's
   size; no statement reads it.  The degree-8 and degree-7 branches of the
   source are compile-time alternatives and are not carried over. */

#include "../../header/amd_aocl-logf.h"

const float amd_aocl_logf_poly[12] = {
  0.0f,               /* c0 */
  1.0f,               /* c1 */
  -0x1.000004p-1f,    /* c2 */
  0x1.55545ep-2f,     /* c3 */
  -0x1.fffbp-3f,      /* c4 */
  0x1.99fc74p-3f,     /* c5 */
  -0x1.56061ep-3f,    /* c6 */
  0x1.1cba2ap-3f,     /* c7 */
  -0x1.ea79f2p-4f,    /* c8 */
  0x1.26f1fep-3f,     /* c9 */
  -0x1.17b714p-3f,    /* c10 */
  0.0f                /* reserved slot, never read by POLY_EVAL_10 */
};
