/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2023-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/aarch64/fpu/advsimd/logf.c */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* Provenance and the shared constant table of the arm_advsimd logf cells;
   every logf/arm_advsimd-logf_m<LMUL>.c includes this file.  One translation
   unit and one public symbol per cell: _ZGV{1,2,4,8}Nxv_logf.

   AArch64 Advanced SIMD (Neon) kernel -> RVV intrinsics.
   Source algorithm: GNU libc sysdeps/aarch64/fpu/advsimd/logf.c
     entry V_NAME_F1 (log) at :108-:130 (4 lanes, symbol _ZGVnN4v_logf,
     design error 3.34 ulp per :32, observed 2.85 + 0.5),
     inline kernel inline_logf at :54-:74,
     special path special_case at :76-:102,
     constant struct data at :22-:52.
   The AArch64 file is a pure binary32 single-polynomial kernel: there is no
   lookup table, the reduction is the bit-word trick
     u_off = asuint (x) - 0x3f2aaaab;  n = (int32_t) u_off >> 23;
     u = (u_off & 0x007fffff) + 0x3f2aaaab;  r = asfloat (u) - 1;
   and the polynomial is evaluated with fused multiply-add, so the rounding
   order is part of the algorithm and is preserved statement by statement.

   Algorithm (upstream statements -> migration lines, valid for every cell)
   -----------------------------------------------------------------------
     :115 u_off = bits (x) - off         迁移 logf/arm_advsimd-logf_m1.c:93
     :118-:119 n = (int32_t) u_off >> 23 迁移 logf/arm_advsimd-logf_m1.c:130
          (vcvtq_f32_s32 (vshrq_n_s32 (u_off, 23)), i.e. an arithmetic shift
          then a signed-to-float conversion; both are done as vector ops)
     :57  c1350 = {c1, c3, c5, c0}       迁移 logf/arm_advsimd-logf_m1.c:70-:74
          (upstream loads the four scalars as one vector and indexes them by
          lane; the migration reads the same four bit patterns from the shared
          table, same values, same order, same fma operands)
     :58  u = (u_off & mask) + off       迁移 logf/arm_advsimd-logf_m1.c:66-:67
     :59  r = asfloat (u) - 1            迁移 logf/arm_advsimd-logf_m1.c:68
     :62  r2 = r*r                       迁移 logf/arm_advsimd-logf_m1.c:69
     :64-:67 p/q/y Horner with c1/c3/c5/c0 -> 迁移 logf/arm_advsimd-logf_m1.c:70-:76
     :69-:70 q += p*r2; y += q*r2        迁移 logf/arm_advsimd-logf_m1.c:77-:78
     :71  p = r + ln2*n                  迁移 logf/arm_advsimd-logf_m1.c:79
     :73  return p + y*r2                迁移 logf/arm_advsimd-logf_m1.c:80
     :121-:122 special = ((u_off - lower) >= bound) -> 迁移 logf/arm_advsimd-logf_m1.c:94-:96
     :123-:124 u16 pre-filter            迁移 logf/arm_advsimd-logf_m1.c:137
          (upstream pre-filters with a u16 high-nibble compare; the migration
          tests the same u32 special mask with vfirst, identical lane set)
     :127-:129 branch                    迁移 logf/arm_advsimd-logf_m1.c:137-:145
     :79  x_sqrt = vsqrtq_f32 (x)        迁移 logf/arm_advsimd-logf_m1.c:139
     :81-:85 sqrt reduction + inline_logf -> 迁移 logf/arm_advsimd-logf_m1.c:140-:143
     :89  y *= 2.0f                      迁移 logf/arm_advsimd-logf_m1.c:144
     :92-:94 is_infnan (x >= asuint (+inf)) -> 迁移 logf/arm_advsimd-logf_m1.c:108
     :94  infnan_or_zero |= (x == 0)     迁移 logf/arm_advsimd-logf_m1.c:101
     :96  select nan                     迁移 logf/arm_advsimd-logf_m1.c:152-:153
     :97-:99 select pinf                 迁移 logf/arm_advsimd-logf_m1.c:154
     :98-:100 select minf                迁移 logf/arm_advsimd-logf_m1.c:155
   The four cells share this line layout, so every line number above is valid
   for m1, m2, m4 and m8 alike.

   表项数 = 8 polynomial/ln2 constants, 常量数 = 4 reduction bit words
   -------------------------------------------------------------------
   The upstream struct data holds 13 data fields.  The migration keeps the 8
   hot-path values as one float table and the 4 uint32 bit words as one uint32
   table:
     arm_advsimd_logf_coeff[0..3] = {c1, c3, c5, c0}  (upstream c1350 lanes 0-3)
     arm_advsimd_logf_coeff[4..7] = {c2, c4, c6, ln2} (upstream vector fields)
     arm_advsimd_logf_words[0..3] = {off, offset_lower_bound, special_bound,
                                     mantissa_mask}
   c0..c6 and ln2 are the exact bit patterns of logf.c:33-:40 (c2/c4/c6/ln2 are
   V4 () splats of the same scalars, so one entry each).  off, offset_lower_bound,
   special_bound and mantissa_mask are logf.c:44-:48; offset_lower_bound is the
   wrapped 0x00800000 - 0x3f2aaaab = 0xc1555555 that the upstream data section
   stores, kept as one word so the special test stays the upstream expression
   ((u_off - lower) >= bound) instead of a re-derived mask.  special_bound_u16
   (logf.c:47) is only the u16 pre-filter value and is not read by the
   migration, which tests the u32 mask directly.  The three special-value vector
   constants of logf.c:49-:51 are not table entries either: the migration writes
   their bit patterns (0x7f800000 / 0xff800000 / 0x7fc00000) as macros below,
   because a narrowing float literal would depend on the active rounding mode.

   特殊路径对照 (upstream logf.c -> migration cell)
   ------------------------------------------------
   * 正有限 x != 1 -> NX: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:73 (vfmaq_f32 收尾一次舍入) -> 迁移 logf/arm_advsimd-logf_m1.c:165 (flag_nx probe, 结果丢弃)
   * 正有限 x != 1 -> NX: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:73 (vfmaq_f32 收尾一次舍入) -> 迁移 logf/arm_advsimd-logf_m2.c:165 (flag_nx probe, 结果丢弃)
   * 正有限 x != 1 -> NX: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:73 (vfmaq_f32 收尾一次舍入) -> 迁移 logf/arm_advsimd-logf_m4.c:165 (flag_nx probe, 结果丢弃)
   * 正有限 x != 1 -> NX: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:73 (vfmaq_f32 收尾一次舍入) -> 迁移 logf/arm_advsimd-logf_m8.c:165 (flag_nx probe, 结果丢弃)
   * +-0 -> -inf 且 DZ: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:98-:100 (vceqzq_f32 -> vbslq_f32 (d->minf)) -> 迁移 logf/arm_advsimd-logf_m1.c:166 (flag_dz probe, 结果丢弃)
   * +-0 -> -inf 且 DZ: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:98-:100 (vceqzq_f32 -> vbslq_f32 (d->minf)) -> 迁移 logf/arm_advsimd-logf_m2.c:166 (flag_dz probe, 结果丢弃)
   * +-0 -> -inf 且 DZ: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:98-:100 (vceqzq_f32 -> vbslq_f32 (d->minf)) -> 迁移 logf/arm_advsimd-logf_m4.c:166 (flag_dz probe, 结果丢弃)
   * +-0 -> -inf 且 DZ: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:98-:100 (vceqzq_f32 -> vbslq_f32 (d->minf)) -> 迁移 logf/arm_advsimd-logf_m8.c:166 (flag_dz probe, 结果丢弃)
   * 负域 / -inf / sNaN -> qNaN 且 NV: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:79 (vsqrtq_f32 对负输入) 与 :96 (vbslq_f32 (d->nan)) -> 迁移 logf/arm_advsimd-logf_m1.c:168 (flag_nv probe, 结果丢弃)
   * 负域 / -inf / sNaN -> qNaN 且 NV: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:79 (vsqrtq_f32 对负输入) 与 :96 (vbslq_f32 (d->nan)) -> 迁移 logf/arm_advsimd-logf_m2.c:168 (flag_nv probe, 结果丢弃)
   * 负域 / -inf / sNaN -> qNaN 且 NV: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:79 (vsqrtq_f32 对负输入) 与 :96 (vbslq_f32 (d->nan)) -> 迁移 logf/arm_advsimd-logf_m4.c:168 (flag_nv probe, 结果丢弃)
   * 负域 / -inf / sNaN -> qNaN 且 NV: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:79 (vsqrtq_f32 对负输入) 与 :96 (vbslq_f32 (d->nan)) -> 迁移 logf/arm_advsimd-logf_m8.c:168 (flag_nv probe, 结果丢弃)
   * +inf -> +inf 且不置旗: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:97-:99 (vceqq_f32 (x, d->pinf)) -> 迁移 logf/arm_advsimd-logf_m1.c:154 (位型合并 0x7f800000)
   * x == 1.0f -> +0 且不置旗: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:58-:73 (u_off == off, r == 0, 各级均精确) -> 迁移 logf/arm_advsimd-logf_m1.c:66-:80 (同一批常量与同一 fma 次序)
   * x == 1.0f -> 返回位强制 +0（RDN 下序列末两次加法把相反符号的零相加会得到 -0）: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:73 (vfmaq_f32 (p, y, r2) 收尾) 与 C 语义要求 log (1) == +0 -> 迁移 logf/arm_advsimd-logf_m1.c:179 (位型合并 0x00000000，onem 选通；四格同版式，m2/m4/m8 亦在 :179，位合并不置旗)
   * qNaN -> qNaN 且不置旗: 上游 sysdeps/aarch64/fpu/advsimd/logf.c:92-:96 (vbslq_f32 (d->nan)) -> 迁移 logf/arm_advsimd-logf_m1.c:152 (位型合并 0x7fc00000)

   强制偏离（逐条给出理由与后果）
   ------------------------------
   偏离 1（强制）：特殊 lane 在进入约化前被替换为 1.0f，而不再把原始位字直接
     送进约化。上游 :127-:128 把特殊 lane 也交给 special_case，再用 :96-:100 的
     三个 select 丢弃它算出来的垃圾值；那样做会给 x==0、负数与 NaN lane 额外
     置 NX（这些位字经 ln2*n 与多项式必然是病态值），违反 §5 的「不得置未要求
     的异常标志」。1.0f 是内核的精确不动点（r == 0、n == 0、结果为 +0 且不置
     旗），所以被丢弃的 lane 不产生任何标志；特殊 lane 的返回值仍由 :152-:155
     的位型合并逐位给出，最终输出与上游逐位相同（qNaN 统一为 0x7fc00000，即
     RISC-V 标量返回值）。
   偏离 2（强制）：置旗与取值彻底分离。上游 arm_advsimd 对 ±0 只用位选返回
     -inf，全程没有除零，因此根本不置 DZ；对负数/inf/NaN 则通过 :79 的
     vsqrtq_f32 置 NV，而特殊 lane 的垃圾约化还可能带上虚假 NX。迁移按 §5 与
     §13.9 的标量异常契约改为三条独立探针（flag_nx / flag_dz / flag_nv，见上
     表），探针结果全部丢弃、永不进入返回值：既不遗漏 DZ/NV/NX，也不对特殊
     lane 置虚假 NX。「返回特殊值」与「置起粘滞标志」互不依赖，数值路径因此
     不必为产生标志而做任何多余运算。
   偏离 3（非强制）：上游 :123-:124 的 u16 预筛（special_bound_u16）不迁移，
     改为直接对 u32 特殊掩码做 vfirst 判空。lane 集合完全相同，省掉一次窄化
     减法与一次比较；该预筛只是分支友好的快速判空，不影响结果。
   偏离 4（非强制）：上游把 c1,c3,c5,c0 作为一条 float32x4_t 常量向量按 lane
     索引（:57、:64-:67），迁移从共享标量表逐个读取同一批位型并按同一顺序做
     同样的 fma；常量、结合顺序与舍入次数一一对应。 */
#ifndef ARM_ADVSIMD_LOGF_TABLES_H
#define ARM_ADVSIMD_LOGF_TABLES_H

#include <stdint.h>

/* Arm_advsimd_logf_coeff[k] indices (table order = upstream read order: the
   four c1350 lanes first, then the four vector constants).  */
enum
{
  ARM_LOGF_C1 = 0,
  ARM_LOGF_C3,
  ARM_LOGF_C5,
  ARM_LOGF_C0,
  ARM_LOGF_C2,
  ARM_LOGF_C4,
  ARM_LOGF_C6,
  ARM_LOGF_LN2
};

/* Arm_advsimd_logf_words[k] indices (reduction bit words).  */
enum
{
  ARM_LOGF_OFF = 0,
  ARM_LOGF_LOWER,
  ARM_LOGF_SBOUND,
  ARM_LOGF_MANT
};

/* Special-value bit patterns of logf.c:49-:51.  Always bit patterns, never
   float literals: these three words are exactly what the upstream vector
   constants hold, and a narrowing float literal would depend on the active
   rounding mode.  */
#define ARM_LOGF_INF_BITS UINT32_C (0x7f800000)
#define ARM_LOGF_NINF_BITS UINT32_C (0xff800000)
#define ARM_LOGF_QNAN_BITS UINT32_C (0x7fc00000)

/* opt-06 (batch 07) per-cell switch of the r^2 polynomial chain.  The default
   is the Estrin grouping (see the logf/ TUs); a cell can set 0 before the
   reduce body is compiled to fall back to the upstream Horner order.  */
#ifndef ARM_LOGF_ESTRIN
# define ARM_LOGF_ESTRIN 1
#endif

/* The single shared constant table of the four cells: compiled once as a
   support object and archived in front of the cell objects, so the cells share
   one copy instead of carrying a private static copy each.  The names carry
   the arm_advsimd_logf_ prefix so they cannot collide when the candidate
   archives of different sources are merged into libmvec.  */
extern const float arm_advsimd_logf_coeff[8];
extern const uint32_t arm_advsimd_logf_words[4];

#endif /* ARM_ADVSIMD_LOGF_TABLES_H */
