/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from GNU C Library sysdeps/aarch64/fpu/sve/logf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* GNU libc arm_sve logf on RVV: declarations shared by the four VLA-nomask
   cells logf/arm_sve-logf_m{1,2,4,8}.c.  Each cell is one self-contained
   translation unit; only the constant data block in
   common/arm_sve/arm_sve-logf-tables.c is shared, and it is referenced, never
   copied.

   Upstream source and type audit
   ------------------------------
   Source: sysdeps/aarch64/fpu/sve/logf.c of glibc at the frozen stage-1
   commit, symbol _ZGVsMxv_logf (SVE vector calling convention), reached from
   sysdeps/aarch64/fpu/Makefile as a SVE libmvec function.  The routine is a
   native binary32 vector implementation: the data block below is float,
   except the three unsigned bit masks.  The migration therefore keeps the
   target type: source_type = f32, target_type = f32, conversion = none, and
   both the reduction and the polynomial stay in binary32; no lane ever widens
   and no binary64 runtime call is made.

   Upstream algorithm
   ------------------
   Entry (logf.c:118-131): uoff = asuint (x) - OFF; the special class is the
   unsigned test (uoff - LOWER) >= THRESH, which selects x < 2^-126, x <= 0,
   +inf and NaN.  Without a special lane the entry returns v_logf_inline
   (logf.c:52-77):

     u  = uoff & 0x007fffff;
     n  = (int32_t) uoff >> 23;                  sign-extending shift
     u  = u + OFF;  r = asfloat (u) - 1.0f;      x = 2^n * (1 + r)
     r2 = r * r;
     p  = c2 + r*c1;  q = c4 + r*c3;  y = c6 + r*c5;    (fused)
     p  = p + r2*c0;  q = q + r2*p;   y = y + r2*q;     (fused)
     p  = r + n*LN2;  return p + r2*y;                  (fused)

   The special path (logf.c:84-112) scales every special lane by 2^23, reruns
   the kernel, selects ln (2) * 23 for the positive subnormals and NaN for
   everything else, then selects -inf for +-0 and +inf for +inf, and adds the
   selected value to the special-lane kernel result.

   Vector structure
   ----------------
   * Four independent cells, one per LMUL, selected by -mrvv-max-lmul.  Each
     cell owns its reduction, its polynomial and its special-value path; no
     cell calls another and there is no shared core header.
   * VLA scalable, nomask: the entry recomputes SETVLMAX () and processes the
     whole register group, ignoring the caller's vl (the upstream entry takes
     svptrue_b32 lanes in the same way).
   * The nine multiply-adds are fused vfmacc, matching the SVE MLA/MLA_lane
     roundings of the source one for one, so the fast lanes are bit-identical
     to the upstream routine.
   * The classes are computed with integer compares on the bit word only.  Fast
     lanes keep their own input (the upstream special path evaluates the kernel
     on every lane); every other lane is replaced by 1.0f, the exact fixed point
     of the kernel (r = 0, every multiply-add exact, result +0), except the
     positive subnormal lanes, which enter pre-scaled by 2^23 exactly as the
     upstream special path does.  No exceptional lane therefore reaches a
     floating-point operation and no class can raise a stray flag.  The
     remaining special results are merged back as bit patterns: 0xff800000 for
     +-0, 0x7f800000 for +inf, 0x7fc00000 for the negative domain (including
     -inf) and for NaN.  This is a flag-contract deviation from the literal
     upstream select chain, which evaluates the special lanes through the
     kernel; the header records it under the special-path table.
   * No masked *arithmetic* result is ever read back.  The RVV intrinsic
     contract leaves the inactive lanes of a ``_m`` operation undefined, and a
     vmerge only guards the lanes it selects; a later bit-merge that keeps the
     unselected lanes therefore read undefined words (0xffffffff in the first
     build, for the fast lanes of a vector that also had a special lane).
     Every lane-carrying value in this port is now either the product of an
     unmasked operation on operands that are exact outside the target class
     (x * 2^23 on merged 1.0f, acc + merged 0.0f/ln2_23, the flag probes) or a
     bit pattern merged on the bit word.  The section 13.2 self-check
     cross-checks it with a minimal probe: the all-fast vector and the mixed
     fast/special vector now return the same word for the same lane.

   State and ABI
   -------------
   * frm is neither read nor written; the caller's rounding mode is preserved.
     No CSR is accessed by any cell.
   * errno is never written (no errno access in any cell).
   * The sticky flags reproduce the libm logf contract exactly: DZ for +-0,
     NV for the negative domain (including -inf) and for signalling NaN, NX
     for every other positive finite input except 1.0f, and no flag for +inf
     and quiet NaN.  DZ and NV cannot come from the kernel without appearing on
     lanes whose class forbids them, so each cell raises them with two
     lane-masked probes: 1.0f / 0.0f on the +-0 lanes for DZ and 0.0f / 0.0f on
     the negative-domain and signalling-NaN lanes for NV, where every inactive
     lane evaluates the exact 1.0f / 1.0f.  NX is raised by a third lane-masked
     probe rather than by the kernel: log (x) is transcendental, so a binary32
     argument other than 1.0f never has an exactly representable logarithm, yet
     the kernel's own arithmetic is exact for x = 2**k (r = 0, the result is the
     exactly multiplied n * ln2); the probe multiplies 0.1f * 3.0f on every
     finite positive lane except 1.0f (inexact, NX only) and 1.0f * 3.0f
     elsewhere (exact, no flag).  All three probe results are discarded with an
     empty asm statement; see the probe registration below.
   * Every cell exports exactly one symbol, _ZGV{1,2,4,8}Nxv_logf, with the
     scalable vector calling convention.

   Accuracy contract
   -----------------
   The cells keep the upstream constants, evaluation order and fused
   multiply-adds, so the maximum error is the one the upstream comment states
   (logf.c:114-117: 3.34 ulp, debug case 0x1.557298p+0).  That is inside the
   <= 3.5 ulp tier and not inside the strict <= 1.0 ulp tier.  The special
   values, the sign of zero and the flag classes are exact.

   Constant table
   --------------
   The upstream struct data is carried in
   common/arm_sve/arm_sve-logf-tables.c as the quad p_0135 = {c0, c1, c3, c5}
   (表项数 = 4: the four coefficients the source loads as one quad-word and
   uses with the _lane form of MLA) plus the nine remaining scalars c2, c4, c6,
   ln2, ln2_23, two_2_23, off, lower and thresh (常量数 = 13 values in the
   upstream data block).  All members are const, frm-independent, and copied
   from the frozen source literals without re-rounding; lower keeps the
   upstream expression 0x00800000 - 0x3f2aaaab, so the wraparound that makes
   the unsigned special test work is the same.  There is no lookup table and no
   VL-dependent table; the only VL boundary is SETVLMAX ().
*/

#ifndef ARM_SVE_LOGF_H
#define ARM_SVE_LOGF_H

#include <stdint.h>

/* Upstream data block: the quad loaded by svld1rq (&d->c0) and used with the
   MLA lane form -- p_0135[0] = c0, [1] = c1, [2] = c3, [3] = c5.  */
extern const float arm_sve_logf_p0135[4];

/* Remaining members of the upstream struct data.  */
extern const float arm_sve_logf_c2;
extern const float arm_sve_logf_c4;
extern const float arm_sve_logf_c6;
extern const float arm_sve_logf_ln2;
extern const float arm_sve_logf_ln2_23;
extern const float arm_sve_logf_two_2_23;
extern const uint32_t arm_sve_logf_off;
extern const uint32_t arm_sve_logf_lower;
extern const uint32_t arm_sve_logf_thresh;

/* Special-value returns: binary32 bit patterns, merged on the bit word so a
   special value never results from a floating-point constant or operation.  */
#define ARM_SVE_LOGF_PINF_BITS 0x7f800000u  /* +inf  */
#define ARM_SVE_LOGF_NINF_BITS 0xff800000u  /* -inf, for +-0  */
#define ARM_SVE_LOGF_QNAN_BITS 0x7fc00000u  /* canonical qNaN  */

/* 特殊路径对照 (upstream sysdeps/aarch64/fpu/sve/logf.c -> migration cells)
   每一条给出上游行号与迁移行号；四档行号相同，逐格列出。

   1. 正次正规数：上游对 special 车道乘 2^23（logf.c:96）、选 ln (2) * 23
      作为修正（logf.c:101）、最后 svadd_m 加回（logf.c:111）。
   上游 sysdeps/aarch64/fpu/sve/logf.c:96 与 :101-111 (svmul_m two_2_23, special_log = ln2_23, svadd_m) -> 迁移 logf/arm_sve-logf_m1.c:197-198 (次正规车道取自身输入、其余车道取 1.0f，再整体乘 2^23，全部车道有定义) 与 logf/arm_sve-logf_m1.c:207-208 (LN2_23 只合并在次正规车道，其余车道加 0.0f，再整体相加)
   上游 sysdeps/aarch64/fpu/sve/logf.c:96 与 :101-111 (svmul_m two_2_23, special_log = ln2_23, svadd_m) -> 迁移 logf/arm_sve-logf_m2.c:197-198 (次正规车道取自身输入、其余车道取 1.0f，再整体乘 2^23，全部车道有定义) 与 logf/arm_sve-logf_m2.c:207-208 (LN2_23 只合并在次正规车道，其余车道加 0.0f，再整体相加)
   上游 sysdeps/aarch64/fpu/sve/logf.c:96 与 :101-111 (svmul_m two_2_23, special_log = ln2_23, svadd_m) -> 迁移 logf/arm_sve-logf_m4.c:197-198 (次正规车道取自身输入、其余车道取 1.0f，再整体乘 2^23，全部车道有定义) 与 logf/arm_sve-logf_m4.c:207-208 (LN2_23 只合并在次正规车道，其余车道加 0.0f，再整体相加)
   上游 sysdeps/aarch64/fpu/sve/logf.c:96 与 :101-111 (svmul_m two_2_23, special_log = ln2_23, svadd_m) -> 迁移 logf/arm_sve-logf_m8.c:197-198 (次正规车道取自身输入、其余车道取 1.0f，再整体乘 2^23，全部车道有定义) 与 logf/arm_sve-logf_m8.c:207-208 (LN2_23 只合并在次正规车道，其余车道加 0.0f，再整体相加)

   2. ±0：上游判 is_minf（logf.c:92）并选 -INFINITY（logf.c:102），libm 契约
      同时要求 DZ。迁移用位型 0xff800000 合并，并用 lane 探针 1.0f/0.0f 置 DZ。
   上游 sysdeps/aarch64/fpu/sve/logf.c:92 与 :102 (svcmpeq x == 0, special_log = -INFINITY) -> 迁移 logf/arm_sve-logf_m1.c:212 (-inf 位型合并) 与 logf/arm_sve-logf_m1.c:177 (flag_dz probe, 结果丢弃)
   上游 sysdeps/aarch64/fpu/sve/logf.c:92 与 :102 (svcmpeq x == 0, special_log = -INFINITY) -> 迁移 logf/arm_sve-logf_m2.c:212 (-inf 位型合并) 与 logf/arm_sve-logf_m2.c:177 (flag_dz probe, 结果丢弃)
   上游 sysdeps/aarch64/fpu/sve/logf.c:92 与 :102 (svcmpeq x == 0, special_log = -INFINITY) -> 迁移 logf/arm_sve-logf_m4.c:212 (-inf 位型合并) 与 logf/arm_sve-logf_m4.c:177 (flag_dz probe, 结果丢弃)
   上游 sysdeps/aarch64/fpu/sve/logf.c:92 与 :102 (svcmpeq x == 0, special_log = -INFINITY) -> 迁移 logf/arm_sve-logf_m8.c:212 (-inf 位型合并) 与 logf/arm_sve-logf_m8.c:177 (flag_dz probe, 结果丢弃)

   3. +inf：上游判 is_pinf（logf.c:93）并选 INFINITY（logf.c:103），契约要求
      原样返回且不置旗。迁移用位型 0x7f800000 合并。
   上游 sysdeps/aarch64/fpu/sve/logf.c:93 与 :103 (svcmpeq x == inf, special_log = INFINITY) -> 迁移 logf/arm_sve-logf_m1.c:215 (+inf 位型合并)
   上游 sysdeps/aarch64/fpu/sve/logf.c:93 与 :103 (svcmpeq x == inf, special_log = INFINITY) -> 迁移 logf/arm_sve-logf_m2.c:215 (+inf 位型合并)
   上游 sysdeps/aarch64/fpu/sve/logf.c:93 与 :103 (svcmpeq x == inf, special_log = INFINITY) -> 迁移 logf/arm_sve-logf_m4.c:215 (+inf 位型合并)
   上游 sysdeps/aarch64/fpu/sve/logf.c:93 与 :103 (svcmpeq x == inf, special_log = INFINITY) -> 迁移 logf/arm_sve-logf_m8.c:215 (+inf 位型合并)

   4. 负定义域与 NaN：上游对非正次正规的 special 车道选 NAN
      （logf.c:101），其中负数和 -inf 按契约返回 qNaN 并置 NV，sNaN 置 NV，
      qNaN 不置旗。迁移用位型 0x7fc00000 合并，并用 lane 探针 0.0f/0.0f
      只对负数（含 -inf）与 sNaN 置 NV。
   上游 sysdeps/aarch64/fpu/sve/logf.c:101 与 :90 (special_log = NAN, is_sub = x > 0) -> 迁移 logf/arm_sve-logf_m1.c:218 (qNaN 位型合并) 与 logf/arm_sve-logf_m1.c:178 (flag_nv probe, 结果丢弃)
   上游 sysdeps/aarch64/fpu/sve/logf.c:101 与 :90 (special_log = NAN, is_sub = x > 0) -> 迁移 logf/arm_sve-logf_m2.c:218 (qNaN 位型合并) 与 logf/arm_sve-logf_m2.c:178 (flag_nv probe, 结果丢弃)
   上游 sysdeps/aarch64/fpu/sve/logf.c:101 与 :90 (special_log = NAN, is_sub = x > 0) -> 迁移 logf/arm_sve-logf_m4.c:218 (qNaN 位型合并) 与 logf/arm_sve-logf_m4.c:178 (flag_nv probe, 结果丢弃)
   上游 sysdeps/aarch64/fpu/sve/logf.c:101 与 :90 (special_log = NAN, is_sub = x > 0) -> 迁移 logf/arm_sve-logf_m8.c:218 (qNaN 位型合并) 与 logf/arm_sve-logf_m8.c:178 (flag_nv probe, 结果丢弃)

   5. 非精确旗（NX）：上游没有对应实现，libm 契约要求除 x = 1.0f 以外的正有限
      输入置 NX。kernel 自身在 x = 2^k 时是精确的（r = 0，n * ln2 逐步精确），
      所以迁移加第三个 lane 探针：需要置 NX 的车道算 0.1f * 3.0f（不精确），
      其余车道算 1.0f * 3.0f（精确），只置 NX 不碰其它旗。
   上游 sysdeps/aarch64/fpu/sve/logf.c:114-117（3.34 ulp 误差与档位依据）-> 迁移 logf/arm_sve-logf_m1.c:186-190 (flag_nx probe, 结果丢弃)
   上游 sysdeps/aarch64/fpu/sve/logf.c:114-117（3.34 ulp 误差与档位依据）-> 迁移 logf/arm_sve-logf_m2.c:186-190 (flag_nx probe, 结果丢弃)
   上游 sysdeps/aarch64/fpu/sve/logf.c:114-117（3.34 ulp 误差与档位依据）-> 迁移 logf/arm_sve-logf_m4.c:186-190 (flag_nx probe, 结果丢弃)
   上游 sysdeps/aarch64/fpu/sve/logf.c:114-117（3.34 ulp 误差与档位依据）-> 迁移 logf/arm_sve-logf_m8.c:186-190 (flag_nx probe, 结果丢弃)

   6. log (1.0f) 的结果符号：上游两条返回路径都直接返回算术结果（fast path
      logf.c:52-77，special path logf.c:84-112），而 1.0f - 1.0f 在 RDN
      （frm=2）下得 -0，尾部 FMA 与 special path 相加的 +0 都保留 -0。
      迁移不改调用者舍入方向，按输入字位 ux == 0x3f800000 选 +0 位型
      0x00000000，fast path 与 special path 各合并一次。
   上游 sysdeps/aarch64/fpu/sve/logf.c:52-77 与 :84-112（直接返回算术结果，RDN 下 log (1.0f) 为 -0） -> 迁移 logf/arm_sve-logf_m1.c:146（fast path +0 位型合并） 与 logf/arm_sve-logf_m1.c:220（special path +0 位型合并）
   上游 sysdeps/aarch64/fpu/sve/logf.c:52-77 与 :84-112（直接返回算术结果，RDN 下 log (1.0f) 为 -0） -> 迁移 logf/arm_sve-logf_m2.c:146（fast path +0 位型合并） 与 logf/arm_sve-logf_m2.c:220（special path +0 位型合并）
   上游 sysdeps/aarch64/fpu/sve/logf.c:52-77 与 :84-112（直接返回算术结果，RDN 下 log (1.0f) 为 -0） -> 迁移 logf/arm_sve-logf_m4.c:146（fast path +0 位型合并） 与 logf/arm_sve-logf_m4.c:220（special path +0 位型合并）
   上游 sysdeps/aarch64/fpu/sve/logf.c:52-77 与 :84-112（直接返回算术结果，RDN 下 log (1.0f) 为 -0） -> 迁移 logf/arm_sve-logf_m8.c:146（fast path +0 位型合并） 与 logf/arm_sve-logf_m8.c:220（special path +0 位型合并）

   无强制偏离：本来源算法即为二进制32，未跨类型改写（conversion = none）。
*/

/* 置旗探针登记（每个探针只出现在赋值和丢弃两处，结果不进入任何输出）
   * flag_dz：1.0f / 0.0f，仅在 ±0 车道产生 DZ；其余车道为 1.0f / 1.0f
     （精确），结果丢弃（asm volatile "vr"，见 logf/arm_sve-logf_m{1,2,4,8}.c
     的对应行）。四档同一口径。
   * flag_nv：0.0f / 0.0f，仅在负数（含 -inf）与 sNaN 车道产生 NV；其余
     车道为 1.0f / 1.0f（精确），结果丢弃（同上）。
   * flag_nx：0.1f * 3.0f，仅在正有限、非特殊且不等于 1.0f 的车道产生 NX
     （0.1f * 3.0f 不精确）；其余车道为 1.0f * 3.0f = 3.0f（精确），不置任何旗。
     结果丢弃（同上）。不能用 kernel 自身的不精确性代替：x = 2^k 时 kernel
     逐步精确（r = 0，n * ln2 恰为可表示值），而真值 ln (2^k) 是无理数，
     契约仍要求 NX。四档同一口径。
   * flag_nx_f：快路径用的同一探针，结果丢弃（asm volatile "vr"）。快路径
     （整组无 special 车道、直接返回 kernel）没有 class 掩码，直接以
     x != 1.0f 作掩码：0.1f * 3.0f 置 NX，其余车道 1.0f * 3.0f 精确、
     不置任何旗。
*/

#endif /* ARM_SVE_LOGF_H */
