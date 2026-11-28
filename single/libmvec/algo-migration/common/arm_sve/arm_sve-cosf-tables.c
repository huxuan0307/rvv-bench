/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/aarch64/fpu/sve/cosf.c and sysdeps/aarch64/fpu/sve/sv_trigf_fallback.h (upstream commit 083fdd7664c8b5ffba0e24d3e099ab26f8611829). */
/* Full license text: see ../../LICENSES.md  (LGPL-2.1-or-later: ../../COPYING.LIB) */

/* Constant data of the arm_sve single-precision vector cosine source: the
   fallback 2/pi expansion shared by the four VLA nomask cells
   cosf/arm_sve-cosf_m{1,2,4,8}.c, which reference it through the extern
   declarations in ../header/arm_sve.h.

   The four 16-entry tables are verbatim from GNU libc
   sysdeps/aarch64/fpu/sve/sv_trigf_fallback.h (trigf_fallback_data).  Row i
   uses q = i - 3 and holds a four-term binary32 expansion of
   frac((2/pi) * 2^(8*q)), biased into [0.5, 1.5).

   This translation unit is pure data: no functions, no includes.  The
   arm_sve_cosf_ symbol prefix keeps the tables distinct from every other
   source once the per-source archives are merged into libmvec.  */

const float arm_sve_cosf_tab_d0[16] = {
  0x1p0f,          0x1.0000a2p0f, 0x1.00a2fap0f, 0x1.45f306p-1f,
  0x1.f306dcp-1f,  0x1.06dc9cp-1f, 0x1.6e4e44p0f, 0x1.4e4416p0f,
  0x1.44152ap0f,   0x1.1529fcp0f,  0x1.29fc28p0f, 0x1.f84ebp-1f,
  0x1.2757d2p0f,   0x1.57d1f6p0f,  0x1.a3ea6ap-1f, 0x1.ea69bcp-1f,
};
const float arm_sve_cosf_tab_d1[16] = {
  0x1.45f306p-25f,  0x1.f306dcp-25f,  -0x1.f246c6p-26f, 0x1.b9391p-26f,
  0x1.391054p-26f,  0x1.1054a8p-26f,  0x1.529fc2p-28f,  -0x1.ac07b2p-25f,
  -0x1.ec5418p-31f, 0x1.3abe9p-27f,   -0x1.505c16p-25f, -0x1.70565ap-27f,
  -0x1.596448p-29f, -0x1.96447ep-25f, -0x1.11f924p-27f, -0x1.f924ecp-27f,
};
const float arm_sve_cosf_tab_d2[16] = {
  0x1.b9391p-50f,   0x1.391054p-50f,  -0x1.df56bp-51f,  0x1.529fc2p-52f,
  0x1.4fe13ap-51f,  -0x1.ec5418p-55f, 0x1.d5f47ep-54f,  0x1.5f47d4p-50f,
  0x1.f534dep-56f,  -0x1.596448p-53f, 0x1.a6ee06p-51f,  0x1.dc0db6p-52f,
  0x1.b6c52cp-57f,  -0x1.24eb54p-51f, -0x1.d6a66cp-52f, 0x1.5993c4p-52f,
};
const float arm_sve_cosf_tab_d3[16] = {
  0x1.529fc2p-76f,  0x1.4fe13ap-75f,  -0x1.ec5418p-79f, 0x1.d5f47ep-78f,
  0x1.7d1f54p-76f,  0x1.f534dep-80f,  -0x1.65912p-79f,  0x1.a6ee06p-75f,
  -0x1.f924ecp-83f, 0x1.b6c52cp-81f,  0x1.b6295ap-76f,  0x1.4acc9ep-79f,
  -0x1.9b0ef2p-82f, 0x1.93c43ap-76f,  -0x1.de37ep-79f,  0x1.c821p-79f,
};
