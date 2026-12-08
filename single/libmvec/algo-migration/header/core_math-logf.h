/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2023-2026 Alexei Sibidanov and Paul Zimmermann. */
/* Derived from CORE-MATH src/binary32/log/logf.c, commit f6c0c3704b636e511e896beb638288218a8d2425 */
/* Full license text: see ../LICENSES.md (core-math MIT section) */

#ifndef CORE_MATH_LOGF_H
#define CORE_MATH_LOGF_H

#include <stdint.h>

/* core_math logf: shared constant tables and the special-path register.

   Provenance
   ----------
   CORE-MATH src/binary32/log/logf.c, commit
   f6c0c3704b636e511e896beb638288218a8d2425 (frozen snapshot kept under
   .dsh/libmvec-ref/core-math), copyright (c) 2023-2026 Alexei Sibidanov and
   Paul Zimmermann, MIT.  The four LMUL cells are independent translation units;
   the only shared objects are these constants and the licence header.

   Upstream file and symbol
   ------------------------
   source_path   = src/binary32/log/logf.c
   source_symbol = cr_logf  (scalar binary32 entry; the four migrated entries
                              are _ZGV{1,2,4,8}Nxv_logf)

   Table sizes (registered for the mechanical table-length check)
   --------------------------------------------------------------
     core_math_logf_tr   表项数=65   centre reciprocals tr[j] = 1/(1+j/64)
     core_math_logf_tl   表项数=65   centre logarithms tl[j], tl[0] carries the
                                    -ln2 low correction
     core_math_logf_b    常量数=3    fast-path coefficients b[0..2]
     core_math_logf_c    常量数=7    refinement polynomial c[0..6]

   The centre index is j = (m + 2^16) >> 17 with m the 23 mantissa bits, so
   0 <= j <= 64 and both tables are read at exactly that index; the cells treat
   the whole VLMAX group as live lanes and never index past 64.

   特殊路径对照（上游语句 -> 迁移实现）
   ----------------------------------
   | 特殊值 / 路径 | 上游 logf.c | 迁移 core_math-logf_m1.c |
   | --- | --- | --- |
   | +-0.0 -> -inf + FE_DIVBYZERO | 上游 logf.c:44-48 | 迁移 core_math-logf_m1.c:235 |
   | +inf -> +inf（不改动） | 上游 logf.c:50 | 迁移 core_math-logf_m1.c:236 |
   | NaN -> quiet NaN，sNaN 置 FE_INVALID | 上游 logf.c:51 | 迁移 core_math-logf_m1.c:110 |
   | 负数有限值 / -inf -> NaN + FE_INVALID | 上游 logf.c:54-55 | 迁移 core_math-logf_m1.c:107 |
   | x == 1.0 -> +0.0（位型 0x00000000），不动旗 | 上游 logf.c:107 | 迁移 core_math-logf_m1.c:234 |
   | 次正规整数规格化 n = clz-8 与指数折叠 | 上游 logf.c:103-105 | 迁移 core_math-logf_m1.c:115 |
   | 一般正有限非 1.0 -> FE_INEXACT（收窄本就非精确） | 上游 logf.c:108-113 | 迁移 core_math-logf_m1.c:167 |
   | 歧义判定 ub != lb | 上游 logf.c:113-114 | 迁移 core_math-logf_m1.c:173 |
   | 精化路径（c 多项式、ln2_lo、tl[j]-tl[0]） | 上游 logf.c:115-122 | 迁移 core_math-logf_m1.c:178 |
   | 低 28 位为零时的 64*dr 微调 | 上游 logf.c:126-129 | 迁移 core_math-logf_m1.c:218 |
   | |x-1| < 2^-10 时直接返回 z+f | 上游 logf.c:116-117 | 迁移 core_math-logf_m1.c:203 |

   偏离登记（判定口径之外的唯一刻意差异）
   -------------------------------------
   上游 as_special() 对负数返回 0.0f/0.0f（NaN 的位型由硬件决定），对 NaN 输入
   返回 x+x（保留载荷，且 sNaN 会置 FE_INVALID）。本迁移按 libmvec 定向契约返回
   规范 quiet NaN 位型 0x7fc00000，并只对 sNaN 置 FE_INVALID（qNaN 不动旗）。
   ±0、+inf、x==1.0 与一般有限正数四条路径逐语句对齐上游，无其它偏离。

   掩码纪律（第 2、3 轮返工加固）
   -----------------------------
   歧义判定的两次窄化（vfncvt）只在 gen_m 生效，其 inactive lane 未定义，
   因此窄化结果回宽到 binary64 的 vfwcvt 必须携带同一 gen_m 掩码（inactive
   lane 不参与求值、不置标志）；ub!=lb 的 vmfne 同样带 gen_m，并且比较结果
   再与 gen_m 相交后才用于 vcpop 分派——inactive 位置的比较结果无论被写成 0
   还是保留旧位，都不会进入分派。这样调用前残留在寄存器里的 sNaN 位型既不
   会被求值（不置 FE_INVALID），也不会经 vcpop 误入上游 115-129 的精化分支。

   置旗探针登记（每格 1 个置旗探针，结果丢弃）
   -----------------------------------------
   | 探针 | 位置 | 处置 |
   | --- | --- | --- |
   | flag_nx | 迁移 core_math-logf_m1.c:252 | 结果丢弃（asm volatile "vr" 汇出，只保留 FE_INEXACT 副作用） |
   | flag_dz | 迁移 core_math-logf_m1.c:254 | 结果丢弃（asm volatile "vr" 汇出，只保留 FE_DIVBYZERO 副作用） |
   | flag_nv | 迁移 core_math-logf_m1.c:256 | 结果丢弃（asm volatile "vr" 汇出，只保留 FE_INVALID 副作用） |
   | flag_nx | 四个 LMUL 格同构（m2/m4/m8 同语句，m8 走两半组） | 结果丢弃 |
*/

extern const double core_math_logf_tr[65];
extern const double core_math_logf_tl[65];
extern const double core_math_logf_b[3];
extern const double core_math_logf_c[7];

#endif /* CORE_MATH_LOGF_H */
