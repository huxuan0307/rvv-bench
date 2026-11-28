/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from glibc sysdeps/aarch64/fpu/advsimd/cosf.c and sysdeps/aarch64/fpu/advsimd/v_trigf_fallback.h, glibc revision 083fdd7664c8b5ffba0e24d3e099ab26f8611829. */
/* Full license text: see ../../LICENSES.md  (LGPL-2.1-or-later: ../../COPYING.LIB) */

/* arm_advsimd cosf: the source's two constant tables, one read-only copy
   shared by the LMUL1/2/4/8 cells instead of a static copy per cell.

   FOUR_OVER_PI[16][4], flattened row-major: row i holds a 4-term binary32
   expansion of frac ((4/pi) * 2^(8*q)) for q = i - 3.  Flattening the rows is
   what lets the indexed gather of the special domain reproduce the source's
   transposed load, which in turn is why the table is addressed by element
   index (row & 15) * 4 + k.

   SINCOS_K_PI_OVER_4[8][2], flattened: { sin (k*pi/4), cos (k*pi/4) },
   k < 8, looked up as (k & 7) * 2 + {0, 1}.

   The symbols carry the arm_advsimd_cosf_ prefix so that they cannot collide
   with another source's tables once this archive is merged into libmvec.  */

#include "../../header/arm_advsimd.h"

const float arm_advsimd_cosf_four_over_pi[64] = {
  0x1.000002p0f,  -0x1.7419f2p-25f, -0x1.1b1bbep-51f, -0x1.5ac07cp-76f,
  0x1.000146p0f,  -0x1.9f246cp-29f, -0x1.bbead6p-55f, -0x1.ec5418p-86f,
  0x1.0145f4p0f,  -0x1.f246c6p-25f, -0x1.df56bp-50f,  -0x1.ec5418p-78f,
  0x1.45f306p0f,  0x1.b9391p-25f,   0x1.529fc2p-51f,  0x1.d5f47ep-77f,
  0x1.e60dbap-1f, -0x1.8ddf56p-26f, -0x1.603d8ap-51f, -0x1.05c15ap-76f,
  0x1.06dc9cp0f,  0x1.1054a8p-25f,  -0x1.ec5418p-54f, 0x1.f534dep-79f,
  0x1.b9391p-1f,  0x1.529fc2p-27f,  0x1.d5f47ep-53f,  -0x1.65912p-78f,
  0x1.391054p-1f, 0x1.4fe13ap-26f,  0x1.7d1f54p-51f,  -0x1.6447e4p-76f,
  0x1.1054a8p-1f, -0x1.ec5418p-30f, 0x1.f534dep-55f,  -0x1.f924ecp-82f,
  0x1.2a53f8p0f,  0x1.3abe9p-26f,   -0x1.596448p-52f, 0x1.b6c52cp-80f,
  0x1.53f84ep0f,  0x1.5f47d4p-25f,  0x1.a6ee06p-50f,  0x1.b6295ap-75f,
  0x1.f09d6p-1f,  -0x1.70565ap-26f, 0x1.dc0db6p-51f,  0x1.4acc9ep-78f,
  0x1.4eafa4p0f,  -0x1.596448p-28f, 0x1.b6c52cp-56f,  -0x1.9b0ef2p-81f,
  0x1.5f47d4p-1f, 0x1.a6ee06p-26f,  0x1.b6295ap-51f,  -0x1.b0ef1cp-77f,
  0x1.47d4d4p-1f, -0x1.11f924p-26f, -0x1.d6a66cp-51f, -0x1.de37ep-78f,
  0x1.d4d378p-1f, -0x1.f924ecp-26f, 0x1.5993c4p-51f,  0x1.c821p-78f,
};

const float arm_advsimd_cosf_sincos_k_pi_over_4[16] = {
  0.0f,          0x1p0f,
  0x1.6a09e6p-1f, 0x1.6a09e6p-1f,
  0x1p0f,         0.0f,
  0x1.6a09e6p-1f, -0x1.6a09e6p-1f,
  0.0f,          -0x1p0f,
  -0x1.6a09e6p-1f, -0x1.6a09e6p-1f,
  -0x1p0f,        0.0f,
  -0x1.6a09e6p-1f, 0x1.6a09e6p-1f,
};
