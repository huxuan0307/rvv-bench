/* SPDX-License-Identifier: BSD-3-Clause */
/* Copyright (C) 2008-2026 Advanced Micro Devices, Inc. */
/* Derived from aocl-libm-ose (amd/aocl-libm-ose) @155b5ab00879dd0d4fcf89aa602415ced5546218: src/optimized/remainder_piby2_f.h */
/* Full license text: see ../../LICENSES.md */

/* amd_aocl cosf constant tables: the Payne-Hanek 2/pi byte stream and the two
   pi/2 scaling tables of src/optimized/remainder_piby2_f.h in aocl-libm-ose.

   This is the one translation unit of pure constant data for the amd_aocl cosf
   cells: it is compiled as a support object and archived before the four
   cell objects, so each cell reaches the tables through the declarations in
   ../header/amd_aocl.h instead of carrying a private copy.  The symbols carry
   the amd_aocl_cosf_ prefix so they cannot collide with another source's
   tables once the objects meet in one libmvec. */

#include <stdint.h>

/* ---- src/optimized/remainder_piby2_f.h --------------------------------- */

/* 2/pi byte stream; a few extra trailing bytes keep a single 8-byte window
 * read valid for every float exponent. */
const uint8_t amd_aocl_cosf_two_by_pi_tail_P2F[40] = {
     65, 14,241,100, 86,138,109,  3,119,211,212, 71, 95,157,240,167,
     84, 16, 57,185, 13,230,139,  2,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0
};

/* pi/2 * 2^(i-54), indexed by (xexp & 7); scales the leading fraction. */
const double amd_aocl_cosf_sph_P2F[8] = {
    0x1.921fb54442d18p-54, 0x1.921fb54442d18p-53, 0x1.921fb54442d18p-52,
    0x1.921fb54442d18p-51, 0x1.921fb54442d18p-50, 0x1.921fb54442d18p-49,
    0x1.921fb54442d18p-48, 0x1.921fb54442d18p-47
};
/* pi/2 * 2^(i-118), indexed by (xexp & 7); scales the leftover fraction word. */
const double amd_aocl_cosf_slp_P2F[8] = {
    0x1.921fb54442d18p-118, 0x1.921fb54442d18p-117, 0x1.921fb54442d18p-116,
    0x1.921fb54442d18p-115, 0x1.921fb54442d18p-114, 0x1.921fb54442d18p-113,
    0x1.921fb54442d18p-112, 0x1.921fb54442d18p-111
};
