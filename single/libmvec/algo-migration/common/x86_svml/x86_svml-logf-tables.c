/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2014-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/x86_64/fpu/svml_s_logf_data.S (the __svml_slogf_data table) */
/* Full license text: see ../../LICENSES.md  (LGPL-2.1-or-later: ../../COPYING.LIB) */

/* Shared constant table of the x86_svml logf cells; the only translation unit
   of this candidate that holds data instead of code.  It is compiled once as a
   support object and archived in front of the cell objects, so the four cells
   share one copy instead of carrying a private static copy each.

   The symbol carries the <source>_logf_ prefix so it cannot collide with
   another source's table when the candidate archives are merged into libmvec.

   The 13 entries are the ones the upstream hot paths read; the blob declares
   16 entries (_sInfs/_sOnes/_sZeros are the per-source padding rows that the
   logf kernels never load).  Values are the exact bit patterns of
   svml_s_logf_data.S:32-76, in table order, byte for byte: the migration does
   not retune them (the 13 upstream values are kept as they are).

   The polynomial itself does not live here: the eight refit coefficients are
   a separate float array below, see ../../header/x86_svml-logf.h deviation 2.
   They are stored as float rather than as a u32 bit pattern on purpose: the
   hot paths only need them as f32 values, so an flw straight into the scalar
   FP register replaces the load-word + bit-move pair that a u32 table would
   need (two instructions per coefficient instead of three).

   The second block is the data of the scalar fallback.  Every lane outside
   the hot mask is spilled by the assembly kernels and handed to scalar logf
   (svml_s_logf4_core_sse4.S:180 and :189 call JUMPTARGET (logf), i.e. glibc
   __logf in sysdeps/ieee754/flt-32/e_logf.c).  That entry reduces a
   *subnormal* argument with a 16-entry {invc, logc} table, a three-term
   search polynomial and binary64 arithmetic, narrowing once at the end
   (e_logf.c:61-86, data from e_logf_data.c).  The static subnormal lanes go
   through the same reduction, so their value, NX flag and binary64 rounding
   are the upstream fallback's.  Values are copied from e_logf_data.c.  */

#include <stdint.h>

const uint32_t x86_svml_logf_coeff[13] = {
  UINT32_C (0xbf000000),	/* _sPoly_1     -5.0e-1                    */
  UINT32_C (0x3eaaaee7),	/* _sPoly_2      3.3336564898490905761718750e-1 */
  UINT32_C (0xbe80061d),	/* _sPoly_3     -2.50046640634536743164062e-1 */
  UINT32_C (0x3e4afb81),	/* _sPoly_4      1.9822503626346588134765625e-1 */
  UINT32_C (0xbe289358),	/* _sPoly_5     -1.64624571800231933593750e-1 */
  UINT32_C (0x3e2db86b),	/* _sPoly_6      1.6964881122112274169921875e-1 */
  UINT32_C (0xbe1b6a22),	/* _sPoly_7     -1.51772052049636840820312e-1 */
  UINT32_C (0x00800000),	/* _iHiDelta     0x00800000                */
  UINT32_C (0x01000000),	/* _iLoRange     0x01000000                */
  UINT32_C (0x3f2aaaab),	/* _iBrkValue    2/3, the mantissa break   */
  UINT32_C (0x007fffff),	/* _iOffExpoMask significand mask          */
  UINT32_C (0x3f800000),	/* _sOne         1.0f                     */
  UINT32_C (0x3f317218)		/* _sLn2         log(2)                   */
};

/* Refit log (1+R) = R + R^2*P(R) coefficients of the four logf hot paths
   (x86_svml-logf.h deviation 2): true-ULP-weighted minimax over the reachable
   reduction set, exact bit patterns.  The upstream table above is left
   untouched; only the polynomial is replaced.  */
const float x86_svml_logf_poly[8] = {
  -4.999998509883880615234375e-1f,	/* _sPoly_1  coeff of R^2 */
   3.33333194255828857421875e-1f,	/* _sPoly_2  coeff of R^3 */
  -2.50032871961593627929688e-1f,	/* _sPoly_3  coeff of R^4 */
   2.00030177831649780273438e-1f,	/* _sPoly_4  coeff of R^5 */
  -1.65114238858222961425781e-1f,	/* _sPoly_5  coeff of R^6 */
   1.41438275575637817382812e-1f,	/* _sPoly_6  coeff of R^7 */
  -1.48675113916397094726562e-1f,	/* _sPoly_7  coeff of R^8 */
   1.32697716355323791503906e-1f	/* _sPoly_8  coeff of R^9 */
};

/* glibc scalar logf (__logf) lookup data for the spilled lanes, copied from
   sysdeps/ieee754/flt-32/e_logf_data.c (LOGF_TABLE_BITS = 4, so 16 rows).  */
const double x86_svml_logf_ref_invc[16] = {
  0x1.661ec79f8f3bep+0,	/* [0] */
  0x1.571ed4aaf883dp+0,
  0x1.49539f0f010bp+0,
  0x1.3c995b0b80385p+0,
  0x1.30d190c8864a5p+0,
  0x1.25e227b0b8eap+0,
  0x1.1bb4a4a1a343fp+0,
  0x1.12358f08ae5bap+0,
  0x1.0953f419900a7p+0,
  0x1p+0,
  0x1.e608cfd9a47acp-1,
  0x1.ca4b31f026aap-1,
  0x1.b2036576afce6p-1,
  0x1.9c2d163a1aa2dp-1,
  0x1.886e6037841edp-1,
  0x1.767dcf5534862p-1,	/* [15] */
};

const double x86_svml_logf_ref_logc[16] = {
  -0x1.57bf7808caadep-2,	/* [0] */
  -0x1.2bef0a7c06ddbp-2,
  -0x1.01eae7f513a67p-2,
  -0x1.b31d8a68224e9p-3,
  -0x1.6574f0ac07758p-3,
  -0x1.1aa2bc79c81p-3,
  -0x1.a4e76ce8c0e5ep-4,
  -0x1.1973c5a611cccp-4,
  -0x1.252f438e10c1ep-5,
  0x0p+0,
  0x1.aa5aa5df25984p-5,
  0x1.c5e53aa362eb4p-4,
  0x1.526e57720db08p-3,
  0x1.bc2860d22477p-3,
  0x1.1058bc8a07ee1p-2,
  0x1.4043057b6ee09p-2,	/* [15] */
};

/* Search polynomial (A[0], A[1], A[2]) and ln2 of e_logf_data.c:
   poly = { -0x1.00ea348b88334p-2, 0x1.5575b0be00b6ap-2,
            -0x1.ffffef20a4123p-2 }, ln2 = 0x1.62e42fefa39efp-1.  */
const double x86_svml_logf_ref_poly[3] = {
  -0x1.00ea348b88334p-2,
  0x1.5575b0be00b6ap-2,
  -0x1.ffffef20a4123p-2
};

const double x86_svml_logf_ref_ln2 = 0x1.62e42fefa39efp-1;
