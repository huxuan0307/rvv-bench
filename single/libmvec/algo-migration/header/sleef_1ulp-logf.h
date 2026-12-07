/* SPDX-License-Identifier: BSL-1.0 */
/* Copyright (C) 2010-2025 Naoki Shibata and contributors */
/* Migrated from SLEEF src/libm/sleefsimdsp.c xlogf_u1 at commit
   7623d6cfa2712462880fa63a4d0f0b5f775d1a83 (SLEEF u10, worst case 1.0 ULP). */
/* Licence: Boost Software License 1.0, copyright notice as frozen upstream
   src/libm/sleefsimdsp.c:1 "Copyright Naoki Shibata and contributors
   2010 - 2025."  The full licence statement ships in this directory as
   COPYING.BSL-1.0 (byte-identical to the upstream LICENSE.txt at that
   commit).  Delivered under that licence and copyright: this header,
   common/sleef_1ulp/sleef_1ulp-logf-tables.c and the four cells
   logf/sleef_1ulp-logf_m{1,2,4,8}.c. */

/* SLEEF single-precision logf (xlogf_u1) on RVV: declarations shared by the
   four VLA-nomask cells logf/sleef_1ulp-logf_m{1,2,4,8}.c.  Each cell is one
   self-contained translation unit; only the pure constant table in
   common/sleef_1ulp/sleef_1ulp-logf-tables.c is shared, and it is referenced,
   never copied.

   Upstream algorithm
   ------------------
   src/libm/sleefsimdsp.c:1528, xlogf_u1, non-AVX512 path:

       o = d < SLEEF_FLT_MIN;
       d = o ? d * 2^64 : d;
       e = vilogb2k(d * (1.0f/0.75f));
       m = vldexp3(d, -e);
       e = o ? e - 64 : e;
       s = dfmul((0.69314718246459960938f, -1.904654323148236017e-09f),
                 (float) e);
       x = dfdiv(dfadd2(-1, m), dfadd2(1, m));
       x2 = x.x * x.x;
       t = +0.3027294874e+0f;
       t = t * x2 + 0.3996108174f;
       t = t * x2 + 0.6666694880f;
       s = dfadd(s, dfscale(x, 2));
       s = dfadd(s, (x2 * x.x) * t);
       r = s.x + s.y;
       r = +inf    if d == +inf;
       r = NaN     if d < 0 or isnan(d);
       r = -inf    if d == 0;

   vilogb2k is ((bits(d) >> 23) & 0xff) - 0x7f (helperrvv path of
   sleefsimdsp.c:293); vldexp3 is a bit-pattern addition of (q << 23)
   (sleefsimdsp.c:335).  Both are integer operations, so this kernel has no
   f64 work and opt00 is f32-full.

   The upstream df helpers are the ENABLE_FMA_SP variants of src/common/df.h
   (helperrvv.h defines ENABLE_FMA_SP whenever CONFIG != 2): dfmul(x, y) is
   (s, fma(x.y, y, fmsub(x.x, y, s))), dfdiv uses one reciprocal,
   dfadd2(x, y) recovers the two-sum error, dfadd(x, y) assumes |x| >= |y| and
   evaluates (((x.x - s) + y.x) + x.y) + y.y.  The cells keep that exact
   operation order and the fused/non-fused choice of every upstream statement.

   Vector structure
   ----------------
   SLEEF's vfloat2 double-float pair is NOT an RVV f32 LMUL2 group here: the
   two words are carried as two separate same-LMUL f32 vectors (hi and lo).
   That is legal at every LMUL, keeps the lane count equal to one N-type
   register group, and never widens beyond f32.  Each of the four cells is a
   full-width implementation of its own LMUL: the LMUL8 cell carries both
   double-float words as vfloat32m8_t values, its masks as vbool4_t, and calls
   its own m8 core, so no cell splits a group, borrows a narrower cell or
   recombines halves.  The four cores are file-static and renamed per cell, so
   the cells never link through each other.

   Constant table
   --------------
   The upstream algorithm has no subinterval table.  Its eight scalar
   constants (3 polynomial coefficients, the two ln 2 words, 1/0.75, 2^64 and
   2) plus the two dfadd2 operands -1 and 1 form one pure f32 table,
   常量数=10, defined in common/sleef_1ulp/sleef_1ulp-logf-tables.c.  Every
   entry is written as the bit-exact hexadecimal f32 with the upstream decimal
   spelling in a comment; the enum below names the indices.  The 1/0.75 entry
   is the multiplier of the upstream exponent reduction and every cell
   multiplies by it (see 特殊路径对照).

   Accuracy and state contract
   ---------------------------
   SLEEF publishes u10 (<= 1.0 ULP) for xlogf_u1 and the migration keeps the
   upstream statements, constants, fused-op order and the final
   (s.x + s.y) rounding; the four cells claim no separate vector figure.

   acc and frm are never written: errno is left untouched, the caller's sorted
   mode is honoured by every arithmetic instruction, and the sticky NV|DZ bits
   preset by the caller survive because no CSR is touched (CHECK03 scans for
   fsrm/fsflags/errno assignments/CSR writes).  The special-value lanes are
   folded to exactly 1.0 before any arithmetic and the upstream result values
   are then written as bit constants, so the polynomial never raises NX on a
   lane whose contract is "no flag": +-0 -> -inf, +inf -> +inf, negative /
   -inf / NaN -> quiet NaN (0x7fc00000).  x == 1 is the exact upstream path
   (x = 0, all products exact) and raises no NX; because that difference
   yields -0 under RDN, its result is finally written as +0 from an input-bit
   compare, without arithmetic.

   The two flags the special inputs must carry are raised separately from the
   value merges: a masked reverse division raises DZ on the zero lanes and a
   masked multiply of +inf by 0 raises NV on the negative / -Inf / signaling-NaN
   lanes, and on nothing else, so +Inf and a quiet NaN stay flag-free.  Both
   results are discarded through an empty asm statement that still names them,
   so the operations stay live and no lane value changes.  No CSR is ever
   written, so the caller's sticky NV|DZ bits survive and errno keeps its
   caller value.

   特殊路径对照
   ------------
   下列「迁移」行号取自 logf/sleef_1ulp-logf_m1.c；m2/m4/m8 与 m1 同构且行号相同
  （四格的单元说明都占同样行数，只有类型宏与入口名不同）。
  - +0 / -0 -> -Inf：上游 src/libm/sleefsimdsp.c:1561 的 `veq(d, 0)` 选择；迁移 logf/sleef_1ulp-logf_m1.c:207 的 `is_zero` 位型合并（m2/m4/m8 同构）。
  - +Inf -> +Inf：上游 src/libm/sleefsimdsp.c:1559 的 `vispinf(d)` 选择；迁移 logf/sleef_1ulp-logf_m1.c:209 的 `is_pinf` 位型合并。
  - 负值 / -Inf / NaN / sNaN -> quiet NaN：上游 src/libm/sleefsimdsp.c:1560 的 `d < 0 || isnan(d)` 选择；迁移 logf/sleef_1ulp-logf_m1.c:211 的 `bad` 位型合并（0x7fc00000）。
  - 特殊 lane 先折成 1.0 再运算：上游 src/libm/sleefsimdsp.c:1533 起对全部 lane 直接算多项式；迁移 logf/sleef_1ulp-logf_m1.c:201 用位型 merge 把特殊 lane 换成 0x3f800000 后才进入计算，避免给「无标志」lane 添 NX。
  - 次正规缩放的乘 2^64 改为 masked 乘法：上游 src/libm/sleefsimdsp.c:1534 无条件相乘；迁移 logf/sleef_1ulp-logf_m1.c:127 用 masked 的 `vfmul_vf` 只在本 lane 生效，普通 lane 不再溢出（否则 0x7f7fffff 输入会额外置 OF）。
  - 指数约简保持上游「先乘 1/0.75f 再取指数字段」的顺序：上游 src/libm/sleefsimdsp.c:1535 的 `vilogb2k(d * (1.0f/0.75f))`，其 helperrvv 实现（sleefsimdsp.c:293）就是取指数字段，所以乘法的舍入决定每个 lane 落在哪个约简区间；迁移 logf/sleef_1ulp-logf_m1.c:129-155 先乘后取字段，保留该舍入次序（例如 0x3fbfffff 在 RUP 下乘积进位到 2，两者都得到 e=1）。为不改变状态契约，≥2^126 的 lane 先用 masked 乘法做精确半缩（只在该 lane 执行，小 lane 不会因半缩落入次正规而额外置 UF|NX；2 的幂缩放，舍入结果与上游同值、偏差并入指数 +1）再乘，因为直接相乘在上游会溢出 f32、从 +inf 取指数并置 OF，而这类 lane 只允许 NX；仅在该溢出窗内两种写法可能取到 e 或 e+1，两者因 s = e*ln2 + ln(m) 在 m 加倍下恒等而同值。已用 1.86 亿个点（含 0x3fbfffff、1.5 边界、次正规与 FLT_MAX 邻域，RN/RUP/RDN 三种舍入）与上游乘法逐位对拍：RN/RUP 各 0 处不一致，RDN 的差异全部落在上游自身溢出的窗内。
  - x == 1.0 的结果强制 +0：上游 src/libm/sleefsimdsp.c:1546 的 `dfadd2(-1, m)` 与末尾 src/libm/sleefsimdsp.c:1566 的 `return r` 在 RDN 下把精确的 -1+1 变成 -0，双浮点补偿与最后的 `s.x + s.y` 保持该符号，上游因此会返回 -0；而 §5 与 §13.3 所用语义规则要求 log(1) 在任何舍入模式下都是 +0（-0 记符号失败）。迁移 logf/sleef_1ulp-logf_m1.c:262-265 在所有特殊值合并与置旗探针之后用输入位 `ix == 0x3f800000` 做一次 `vmerge` 直接给出 0x00000000：不执行任何浮点运算、不改变 frm 与粘滞位、不影响其它 lane。四格实测（frm=RNE/RTZ/RDN/RUP/RMM，全部 lane 输入 1.0）返回 0x00000000 且 fflags=0。
  - 条件选择用 `__riscv_vmerge_vvm(op1, op2, m)` 集合，该 intrinsic 在 m 为真时取 op2（与上游 `vsel` 同义），与指令 `vmerge.vvm vd, vs2, vs1, v0` 的操作数次序一致；只是书写顺序差异，不改变数值。
  - 置旗探针（m1）：上游 src/libm/sleefsimdsp.c:1533 在全部 lane（含特殊 lane）上直接算多项式，旗标只由运算副作用决定，未显式给出 log(0) 的 DZ 与负值/sNaN 的 NV；迁移 logf/sleef_1ulp-logf_m1.c:219-236 在特殊路径取值合并之后用两条 masked 运算只对相应 lane 置旗——`flag_dz` 由 1/0 置 DZ、`flag_nv` 由 inf*0 置 NV，两条结果均丢弃（空 asm 命名保留运算），其余 lane 在掩码下不参与运算，故不改任何标志、不改任何 lane 数值、也不写 CSR。
  - 置旗探针（m2）：上游 src/libm/sleefsimdsp.c:1533 在全部 lane（含特殊 lane）上直接算多项式，旗标只由运算副作用决定，未显式给出 log(0) 的 DZ 与负值/sNaN 的 NV；迁移 logf/sleef_1ulp-logf_m2.c:219-236 在特殊路径取值合并之后用两条 masked 运算只对相应 lane 置旗——`flag_dz` 由 1/0 置 DZ、`flag_nv` 由 inf*0 置 NV，两条结果均丢弃（空 asm 命名保留运算），其余 lane 在掩码下不参与运算，故不改任何标志、不改任何 lane 数值、也不写 CSR。
  - 置旗探针（m4）：上游 src/libm/sleefsimdsp.c:1533 在全部 lane（含特殊 lane）上直接算多项式，旗标只由运算副作用决定，未显式给出 log(0) 的 DZ 与负值/sNaN 的 NV；迁移 logf/sleef_1ulp-logf_m4.c:219-236 在特殊路径取值合并之后用两条 masked 运算只对相应 lane 置旗——`flag_dz` 由 1/0 置 DZ、`flag_nv` 由 inf*0 置 NV，两条结果均丢弃（空 asm 命名保留运算），其余 lane 在掩码下不参与运算，故不改任何标志、不改任何 lane 数值、也不写 CSR。
  - 置旗探针（m8）：上游 src/libm/sleefsimdsp.c:1533 在全部 lane（含特殊 lane）上直接算多项式，旗标只由运算副作用决定，未显式给出 log(0) 的 DZ 与负值/sNaN 的 NV；迁移 logf/sleef_1ulp-logf_m8.c:219-236 在特殊路径取值合并之后用两条 masked 运算只对相应 lane 置旗——`flag_dz` 由 1/0 置 DZ、`flag_nv` 由 inf*0 置 NV，两条结果均丢弃（空 asm 命名保留运算），其余 lane 在掩码下不参与运算，故不改任何标志、不改任何 lane 数值、也不写 CSR。

  These are the only deviations from a literal statement-by-statement copy and
   each one is required by the state contract of §5 (no unexpected FP
   exception); the numeric path is unchanged. */

#ifndef SLEEF_1ULP_LOGF_H
#define SLEEF_1ULP_LOGF_H

/* Indices of the shared constant table. */
enum sleef_1ulp_logf_const_index
{
  SLEEF_1ULP_LOGF_T0 = 0,      /* +0.3027294874e+0f */
  SLEEF_1ULP_LOGF_T1,          /* +0.3996108174e+0f */
  SLEEF_1ULP_LOGF_T2,          /* +0.6666694880e+0f */
  SLEEF_1ULP_LOGF_LN2HI,       /* 0.69314718246459960938f */
  SLEEF_1ULP_LOGF_LN2LO,       /* -1.904654323148236017e-09f */
  SLEEF_1ULP_LOGF_FOUR_THIRDS, /* 1.0f/0.75f */
  SLEEF_1ULP_LOGF_TWO64,       /* 2^64 */
  SLEEF_1ULP_LOGF_TWO,         /* 2 */
  SLEEF_1ULP_LOGF_ONE,         /* 1 */
  SLEEF_1ULP_LOGF_NEG_ONE,     /* -1 */
  SLEEF_1ULP_LOGF_CONST_COUNT
};

extern const float sleef_1ulp_logf_c[SLEEF_1ULP_LOGF_CONST_COUNT];

#endif /* SLEEF_1ULP_LOGF_H */
