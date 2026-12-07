/* SPDX-License-Identifier: Apache-2.0 OR BSD-3-Clause */
/* Copyright (C) 2020 Google LLC */
/* Derived from google/highway @ c7e9bed0ac0506357007d52d2eae0f3880ab19d6, hwy/contrib/math/math-inl.h */
/* Full license text: see ../../LICENSES.md */

/* highway logf: the LogPoly<float> coefficient table shared by the four
   scalable-VLA unmasked RVV cells logf/highway-logf_m{1,2,4,8}.c.  Pure data,
   no code: the candidate archive builder compiles this file once as the
   per-source support object and stores it before the four entry objects, so
   the four cells share one copy instead of each carrying a static copy.

   Upstream math-inl.h, LogImpl<float>::LogPoly (math-inl.h:1048), evaluates
     MulAdd(MulAdd(k2, z4, k0), z2, Mul(MulAdd(k3, z4, k1), z4))
   on z2 = z*z and z4 = z2*z2, with the four binary32 coefficients below.  The
   hex form is the exact binary32 bit pattern of the upstream literal (the
   decimal literal is kept in the comment as it appears upstream).  表项数=4.
   These are the musl logf coefficients (upstream cites musl log.c at :1241);
   musl is MIT-licensed (Copyright (C) 2005-2020 Rich Felker, et al.) and that
   MIT attribution and notice are retained in ../../header/highway-logf.h.

   The symbol carries the highway_logf_ prefix so the table cannot collide
   with another source's tables once the per-source archives are merged into
   one libmvec. */

#include <stdint.h>

/* LogPoly<float> coefficients k0..k3, exact binary32 values. */
const float highway_logf_poly[4] = {
  0x1.555554p-1f, /* k0 = 0.66666662693f  (0x3f2aaaaa) */
  0x1.999c26p-2f, /* k1 = 0.40000972152f  (0x3eccce13) */
  0x1.23d3dcp-2f, /* k2 = 0.28498786688f  (0x3e91e9ee) */
  0x1.f13c4cp-3f  /* k3 = 0.24279078841f  (0x3e789e26) */
};
