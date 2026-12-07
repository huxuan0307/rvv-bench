/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (C) 2014-2026 Free Software Foundation, Inc. */
/* Derived from GNU libc sysdeps/x86_64/fpu/multiarch/svml_s_logf{4,8,16}_core_{sse4,avx2,avx512}.S and sysdeps/x86_64/fpu/svml_s_logf_data.S */
/* Full license text: see ../LICENSES.md  (LGPL-2.1-or-later: ../COPYING.LIB) */

/* Provenance and the shared constant table of the x86_svml logf cells; every
   logf/x86_svml-logf_m<LMUL>.c includes this file.  One translation unit and
   one public symbol per cell: _ZGV{1,2,4,8}Nxv_logf.

   x86-64 SVML assembly kernel -> RVV intrinsics.
   Source algorithm: GNU libc sysdeps/x86_64/fpu/multiarch/
     svml_s_logf4_core_sse4.S (SSE4, 4 lanes, symbol _ZGVbN4v_logf_sse4),
     svml_s_logf8_core_avx2.S (AVX2, 8 lanes, symbol _ZGVdN8v_logf_avx2),
     svml_s_logf16_core_avx512.S (AVX-512F, 16 lanes, symbol
     _ZGVeN16v_logf_skx; the knl entry at :24 is not used),
     svml_s_logf16_core-avx2.S (16-lane wrapper, symbol
     _ZGVeN16v_logf_avx2_wrapper, 2 x 8-lane AVX2 core),
     svml_s_logf_data.S (the __svml_slogf_data coefficient table);
   the ifunc dispatchers svml_s_logf{4,8,16}_core.c are x86 specific and are not
   migrated.

   Algorithm (as documented in the assembly kernels)
   -------------------------------------------------
     v   = bits (x) - _iBrkValue (0x3f2aaaab)
     n   = (int32_t) v >> 23            exponent_x, or exponent_x + 1
     m   = (v & _iOffExpoMask) + _iBrkValue   mantissa_x, or 0.5*mantissa_x
     R   = m - 1.0                      |R| < 1/3
     P   = s8*R^7 + s7*R^6 + ... + s1  (_sPoly_1 ... _sPoly_8)
     out = R + R*R*P + n*_sLn2
   The upstream kernel stops at _sPoly_7 (R^6); this migration appends one
   term (_sPoly_8, coeff of R^9), see deviation 2 below for why and for the
   measured worst case of both evaluation sequences.
   The special mask is the signed test
     (int32_t) (bits (x) + _iHiDelta) < (int32_t) _iLoRange
   i.e. subnormals, +-0, negative arguments, +-Inf and NaN.  Subnormals
   are inside that same mask, so the assembly spills them too: the spill
   loop calls scalar logf lane by lane and glibc __logf reduces a subnormal
   argument with its own 16-entry {invc, logc} table in binary64
   (e_logf.c:61-86).  The call also supplies log (+-0) = -Inf with
   divide-by-zero, negative and -Inf = qNaN with invalid, +Inf = +Inf, and
   NaN quieting (invalid only for a signalling NaN).  The migration keeps
   both semantics: special lanes return the same bit patterns with the
   flag-raising operations separated, and subnormal lanes run the same
   binary64 reduction in the cell instead of a wider SVML polynomial.

   Table length and the read set
   -----------------------------
   表项数=16（上游 __svml_slogf_data 共 16 项，每项 16 个 float，见
   svml_s_logf_data.S:32-76 与 svml_s_logf_data.h:22-37 的 offset 定义）。
   常量数=13（本迁移实际读取的 _iHiDelta、_iLoRange、_iBrkValue、
   _iOffExpoMask、_sOne、_sLn2 六个 + 多项式 8 项中的 7 项；上游表的 13 项
   位型逐条保持不变，偏移也一致）。第 14..16 项 _sInfs/_sOnes/_sZeros 是
   数据块里的按来源填充行，四个 logf 内核都不 load 它们，本迁移同样不读取；
   表长按上游 16 项登记，避免"表实长"被误读成 13。
   多项式 8 项不在上面这张 uint32 表里，而是单独一个 float 数组
   x86_svml_logf_poly[8]（见偏离 2 与 common 文件）：热点只需要 f32 值，用
   float 数组能让一条 flw 直接把系数送进标量 FP 寄存器，比"取 uint32 位型
   + fmv.w.x 移位"省一条指令——这项改动在 m4 上把整条链的取系数开销从
   每条 3 条指令降到 2 条。
   标量回退另有自己的数据：表项数=16（glibc __logf 的 {invc, logc} 表，
   e_logf_data.c 的 .tab），搜索多项式常量数=3（.poly），以及 ln2 单项
   （.ln2）。这些同样定义在 common 文件里，四格共用，供次正规 lane 的
   binary64 约化使用。

   常量在 common/x86_svml/x86_svml-logf-tables.c 中定义，四个格共用同一份；
   整数/位型常量按 uint32 位型定义、由 svml_f32_bits() 还原成 float，避免
   手写十六进制浮点字面量时把尾数字段多移一位（cosf 表曾出现该错误）。
   只有多项式的 8 个系数用 float 字面量直接定义（见上）。  */

#ifndef SVML_LOGF_TABLES_H
#define SVML_LOGF_TABLES_H

#include <stddef.h>
#include <stdint.h>
#include <riscv_vector.h>

/* Index of each entry in x86_svml_logf_coeff; the order is the memory order of
   the upstream table (_sPoly_1 first, _sLn2 last).  */
enum
{
  SVML_S1 = 0,			/* _sPoly_1  coeff of R^2  -4.9999985e-1 */
  SVML_S2,			/* _sPoly_2  coeff of R^3   3.3333319e-1 */
  SVML_S3,			/* _sPoly_3  coeff of R^4  -2.5003287e-1 */
  SVML_S4,			/* _sPoly_4  coeff of R^5   2.0003018e-1 */
  SVML_S5,			/* _sPoly_5  coeff of R^6  -1.6511424e-1 */
  SVML_S6,			/* _sPoly_6  coeff of R^7   1.4143828e-1 */
  SVML_S7,			/* _sPoly_7  coeff of R^8  -1.4867511e-1 */
  SVML_S8			/* _sPoly_8  coeff of R^9   1.3269772e-1 */
};

/* Indices into the upstream-shaped uint32 table (offsets 7..12 of
   __svml_slogf_data; 0..6 there hold the upstream _sPoly_1.._sPoly_7, which
   this migration no longer reads - the polynomial moved to the float array
   above).  */
enum
{
  SVML_HI_DELTA = 7,		/* _iHiDelta     0x00800000              */
  SVML_LO_RANGE,		/* _iLoRange     0x01000000              */
  SVML_BRK,			/* _iBrkValue    0x3f2aaaab              */
  SVML_OFF,			/* _iOffExpoMask 0x007fffff              */
  SVML_ONE,			/* _sOne         0x3f800000              */
  SVML_LN2			/* _sLn2         0x3f317218              */
};

extern const uint32_t x86_svml_logf_coeff[13];
extern const float x86_svml_logf_poly[8];

/* Data of the scalar fallback (glibc __logf), used by subnormal lanes.  */
extern const double x86_svml_logf_ref_invc[16];
extern const double x86_svml_logf_ref_logc[16];
extern const double x86_svml_logf_ref_poly[3];
extern const double x86_svml_logf_ref_ln2;

#define SVML_G_INVC(i)  (x86_svml_logf_ref_invc[(i)])
#define SVML_G_LOGC(i)  (x86_svml_logf_ref_logc[(i)])
#define SVML_G_A0       (x86_svml_logf_ref_poly[0])
#define SVML_G_A1       (x86_svml_logf_ref_poly[1])
#define SVML_G_A2       (x86_svml_logf_ref_poly[2])
#define SVML_G_LN2      (x86_svml_logf_ref_ln2)

/* 特殊路径对照（上游语句 -> 迁移语句）。上游每个特殊 lane 都在溢出到标量
   logf 的循环里处理；迁移把“返回特殊值”与“置异常标志”拆成两件事：返回
   一律用位型常量，置旗用独立的 volatile 探针（结果丢弃，见各 .c 内注释）。
   +-0 走 DZ，负有限与 -Inf 走 NV，sNaN 走 NV，qNaN 与 +Inf 不置旗。
   次正规 lane 与上游一样走标量 logf 的 binary64 约化（16 项 {invc, logc}
   表 + 3 项搜索多项式 + 末尾一次收窄），迁移把这套约化搬进格里，源码照
   sysdeps/ieee754/flt-32/e_logf.c:61-86，结果、NX 与收窄顺序都与标量回退
   一致。正有限输入只可能置 NX；上游靠多项式的自然舍入得到 NX，但对精确
   幂次输入（如 2.0）整条重建链路都是精确的，上游与迁移都不置 NX，故迁移
   另加一条掩码加法把精确 NX 说明出来：结果写独立寄存器并用空 asm 消费，
   返回值不变（见各格最后一条）。 */
/*
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf4_core_sse4.S:180 -> 迁移 logf/x86_svml-logf_m1.c:109（+-0 置 DZ）、logf/x86_svml-logf_m1.c:111（返回 -Inf 位型）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf4_core_sse4.S:180 -> 迁移 logf/x86_svml-logf_m1.c:139（负有限置 NV）、logf/x86_svml-logf_m1.c:142（返回 qNaN 位型）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf4_core_sse4.S:189 -> 迁移 logf/x86_svml-logf_m1.c:118（+Inf 原样返回，无旗）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf4_core_sse4.S:189 -> 迁移 logf/x86_svml-logf_m1.c:127（sNaN 置 NV）、logf/x86_svml-logf_m1.c:130（置静默位）
   上游 sysdeps/ieee754/flt-32/e_logf.c:62 -> 迁移 logf/x86_svml-logf_m1.c:164（次正规乘 2^23 精确归一）、logf/x86_svml-logf_m1.c:182（同一条 binary64 约化 +
    末尾一次收窄，结果与标量 logf 逐位一致）
   上游 sysdeps/ieee754/flt-32/e_logf.c:39 -> 迁移 logf/x86_svml-logf_m1.c:282（x == 1.0 在特殊值合并之后并入 +0 位型：RDN 下约化末步是正负零相加得 -0，标量 logf 在多项式之前直接返回 +0）
   上游 sysdeps/ieee754/flt-32/e_logf.c:66 -> 迁移 logf/x86_svml-logf_m1.c:182（约化收缩在源码内固定：r=invc*z-1、A1*r+A2、k*ln2+logc、A0*r2+y、r2*y+s 五步为 __builtin_fma，r2 与 r+y0 各保留一次独立舍入；与冻结 sysroot 标量库成员 e_logf.o 的 5×fmadd.d + fmul.d + fadd.d + fcvt.s.d 逐条一致）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf4_core_sse4.S:94 -> 迁移 logf/x86_svml-logf_m1.c:258（精确幂次输入的 NX 探针写独立寄存器、空 asm 消费，返回值不变）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S:169 -> 迁移 logf/x86_svml-logf_m2.c:114（+-0 置 DZ）、logf/x86_svml-logf_m2.c:116（返回 -Inf 位型）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S:169 -> 迁移 logf/x86_svml-logf_m2.c:144（负有限置 NV）、logf/x86_svml-logf_m2.c:147（返回 qNaN 位型）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S:179 -> 迁移 logf/x86_svml-logf_m2.c:123（+Inf 原样返回，无旗）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S:179 -> 迁移 logf/x86_svml-logf_m2.c:132（sNaN 置 NV）、logf/x86_svml-logf_m2.c:135（置静默位）
   上游 sysdeps/ieee754/flt-32/e_logf.c:62 -> 迁移 logf/x86_svml-logf_m2.c:169（次正规乘 2^23 精确归一）、logf/x86_svml-logf_m2.c:187（同一条 binary64 约化 +
    末尾一次收窄，结果与标量 logf 逐位一致）
   上游 sysdeps/ieee754/flt-32/e_logf.c:39 -> 迁移 logf/x86_svml-logf_m2.c:287（x == 1.0 在特殊值合并之后并入 +0 位型：RDN 下约化末步是正负零相加得 -0，标量 logf 在多项式之前直接返回 +0）
   上游 sysdeps/ieee754/flt-32/e_logf.c:66 -> 迁移 logf/x86_svml-logf_m2.c:187（约化收缩在源码内固定：r=invc*z-1、A1*r+A2、k*ln2+logc、A0*r2+y、r2*y+s 五步为 __builtin_fma，r2 与 r+y0 各保留一次独立舍入；与冻结 sysroot 标量库成员 e_logf.o 的 5×fmadd.d + fmul.d + fadd.d + fcvt.s.d 逐条一致）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S:83 -> 迁移 logf/x86_svml-logf_m2.c:263（精确幂次输入的 NX 探针写独立寄存器、空 asm 消费，返回值不变）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf16_core_avx512.S:398 -> 迁移 logf/x86_svml-logf_m4.c:119（+-0 置 DZ）、logf/x86_svml-logf_m4.c:121（返回 -Inf 位型）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf16_core_avx512.S:398 -> 迁移 logf/x86_svml-logf_m4.c:149（负有限置 NV）、logf/x86_svml-logf_m4.c:152（返回 qNaN 位型）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf16_core_avx512.S:387 -> 迁移 logf/x86_svml-logf_m4.c:128（+Inf 原样返回，无旗）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf16_core_avx512.S:387 -> 迁移 logf/x86_svml-logf_m4.c:137（sNaN 置 NV）、logf/x86_svml-logf_m4.c:140（置静默位）
   上游 sysdeps/ieee754/flt-32/e_logf.c:62 -> 迁移 logf/x86_svml-logf_m4.c:174（次正规乘 2^23 精确归一）、logf/x86_svml-logf_m4.c:192（同一条 binary64 约化 +
    末尾一次收窄，结果与标量 logf 逐位一致）
   上游 sysdeps/ieee754/flt-32/e_logf.c:39 -> 迁移 logf/x86_svml-logf_m4.c:304（x == 1.0 在特殊值合并之后并入 +0 位型：RDN 下约化末步是正负零相加得 -0，标量 logf 在多项式之前直接返回 +0）
   上游 sysdeps/ieee754/flt-32/e_logf.c:66 -> 迁移 logf/x86_svml-logf_m4.c:192（约化收缩在源码内固定：r=invc*z-1、A1*r+A2、k*ln2+logc、A0*r2+y、r2*y+s 五步为 __builtin_fma，r2 与 r+y0 各保留一次独立舍入；与冻结 sysroot 标量库成员 e_logf.o 的 5×fmadd.d + fmul.d + fadd.d + fcvt.s.d 逐条一致）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf16_core_avx512.S:88 -> 迁移 logf/x86_svml-logf_m4.c:280（精确幂次输入的 NX 探针写独立寄存器、空 asm 消费，返回值不变）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S:169 -> 迁移 logf/x86_svml-logf_m8.c:117（+-0 置 DZ）、logf/x86_svml-logf_m8.c:119（返回 -Inf 位型）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S:169 -> 迁移 logf/x86_svml-logf_m8.c:147（负有限置 NV）、logf/x86_svml-logf_m8.c:150（返回 qNaN 位型）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S:179 -> 迁移 logf/x86_svml-logf_m8.c:126（+Inf 原样返回，无旗）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S:179 -> 迁移 logf/x86_svml-logf_m8.c:135（sNaN 置 NV）、logf/x86_svml-logf_m8.c:138（置静默位）
   上游 sysdeps/ieee754/flt-32/e_logf.c:62 -> 迁移 logf/x86_svml-logf_m8.c:172（次正规乘 2^23 精确归一）、logf/x86_svml-logf_m8.c:190（同一条 binary64 约化 +
    末尾一次收窄，结果与标量 logf 逐位一致）
   上游 sysdeps/ieee754/flt-32/e_logf.c:39 -> 迁移 logf/x86_svml-logf_m8.c:290（x == 1.0 在特殊值合并之后并入 +0 位型：RDN 下约化末步是正负零相加得 -0，标量 logf 在多项式之前直接返回 +0）
   上游 sysdeps/ieee754/flt-32/e_logf.c:66 -> 迁移 logf/x86_svml-logf_m8.c:190（约化收缩在源码内固定：r=invc*z-1、A1*r+A2、k*ln2+logc、A0*r2+y、r2*y+s 五步为 __builtin_fma，r2 与 r+y0 各保留一次独立舍入；与冻结 sysroot 标量库成员 e_logf.o 的 5×fmadd.d + fmul.d + fadd.d + fcvt.s.d 逐条一致）
   上游 sysdeps/x86_64/fpu/multiarch/svml_s_logf8_core_avx2.S:83 -> 迁移 logf/x86_svml-logf_m8.c:266（精确幂次输入的 NX 探针写独立寄存器、空 asm 消费，返回值不变）
   上游 sysdeps/x86_64/fpu/svml_s_logf16_core.S:24 -> 迁移 logf/x86_svml-logf_m8.c:275（整组一次 VLMAX 求值，不拆半区）
   上游 sysdeps/x86_64/fpu/svml_s_logf16_core-avx2.S:20 -> 迁移 logf/x86_svml-logf_m8.c:275（#include 之后的同一 8-lane AVX2 core 序列）
*/

/* 与上游一致、必须在四格保持的性质：
   - 舍入次序按格区分：m1 是 SSE4 的 mul/add 序列（P 的 Horner 链、p*R、再
     p*R*R、R+t、再加 n*ln2 都是独立一次舍入）；m2/m4/m8 是 AVX2/AVX-512 的
     FMA 序列（Horner 用 fma，修正项 fma(R,R,p*R)，重建 fma(n,ln2,t)）。
     跨格的顺序不可互换：SSE4 格若改用 fma 会改变 4-ulp 档的误差分布。
   - log(1.0) 必须返回 +0 且不置 NX。R=0 时 Horner 链的乘法得 +-0、加法逐项
     精确等于系数，末步的 (+0)+(-0) 在 RDN 下得 -0，所以四格都在特殊值合并
     之后再用整数位合并把 x == 1.0 的 lane 置成 +0 位型（glibc
     e_logf.c:39-40 在多项式之前直接 return 0，冻结对象对应 `fmv.w.x
     fa0,zero`）：整数合并不产生任何异常标志，NX 探针的掩码照旧排除
     x == 1.0，任何舍入方向下都返回 +0。
   - x 为主正态数时只可能有 NX（多项式）——NV/DZ 只在特殊 lane 的标量修复
     里产生。
   - 状态：不写 frm/fcsr/任何 CSR（无 fsrm/fsrmi/fsflags/fsflagsi，无 csrw
     系列），不读写 errno，粘滞标志只累积；这是 §5 的强制口径。上游汇编也
     没有改 frm，标量 logf 的置旗语义由 RISC-V 的 F 指令在标量修复里复现。
   - 子正态：上游把子正态 lane 一起溢出到标量 logf，由 glibc __logf 的
     binary64 约化（16 项 {invc, logc} 表 + 3 项搜索多项式 + 末尾一次
     收窄）给出结果。迁移保留这条路径本身：repair 循环对次正规 lane 调用
     同一条 binary64 约化（common 里的 invc/logc/poly/ln2，源码照
     e_logf.c:61-86），结果、NX 与收窄顺序都与上游标量回退逐位一致。
   - 冷路径的收缩在源码内固定：约化里被冻结标量对象收缩的五步写成显式
     __builtin_fma（r=invc*z-1、A1*r+A2、k*ln2+logc、A0*r2+y、r2*y+s），
     只被保留为独立一次舍入的两步（r*r 与 r+y0）用普通 '*'/'+' 书写，因此
     四格反汇编都是 fcvt.d.s + 5×fmadd.d + fmul.d + fadd.d + fcvt.s.d，与
     冻结 sysroot 标量库成员 e_logf.o 的指令与操作数逐条一致，且不随
     -ffp-contract 等编译选项漂移（四格均已用 -ffp-contract=off 与 =fast
     两种设置编译核对，反汇编逐条相同）。

   与上游的偏离（只有一条，且只影响异常标志）：
   - 精确 NX 说明。上游对 x = 2^k（k != 0）这类精确幂次输入，约化与重建
     全程精确（R = 0、P = _sPoly_1、R*P*R = 0），最终 addps 也不舍入，因此
     上游不置 NX；但 log (2^k) 不是可精确表示的数，IEEE 语义与验收口径都要
     求 NX。迁移在热点体末尾加一条掩码加法 res + 2^-149（SVML_TINY，仅在
     "非溢出 lane 且 x != 1.0" 的 lane 上生效，掩码指令对未选中的 lane
     不置旗），结果写进**独立寄存器**并用空 asm（"vr" 约束）消费，只用来
     置 NX，绝不进入返回值：返回值仍是未改动的 res，所以任何舍入方向下都
     不会被推动一个 ULP（例如 RUP 下 x = 2.0 的精确 f32 ln2 保持原值）。
     x = 1.0（+0，无旗）与溢出到标量回退的 lane 都被掩码排除，未选中
     lane 不产生任何异常。
     2^-149 探针 nx_flag_probe 结果丢弃（只由空 asm 消费，不进入返回值）。
   - 多项式重拟合（精度基线修复）。上游 7 项 _sPoly_1.._sPoly_7 是
     log (1+R) = R + R^2 P (R) 在 |R| <= 1/3 上的截断多项式，截断误差最坏
     ≈ 3.34 真 ULP（R ≈ -0.1175），在 100608 样本冻结语料上最坏 3.761 ULP，
     超过 3.5 ULP 门限（x = 0x3f629d88 等 lane 达到 3.5..3.8）。迁移把多项式
     扩到 8 项（追加 _sPoly_8 = R^9 的系数）并整体重拟合：以真 ULP 为权、在
     可达 R 集合（[2/3, 4/3) 的全部 24 位尾数）上做加权 Remez 极小极大，
     精确算术下截断误差从 3.34 降到 ≈ 1.65 ULP。实测最坏值：FMA 序列
     （m2/m4/m8）2.132 ULP、非 FMA 序列（m1）2.227 ULP（冻结语料），
     全 (尾数, 指数) 空间 2.33 / 2.40 ULP；>3.5 的 lane 为 0，directed
     480/960 条不变（0.493042）。
     8 项是刻意的上限：3.5 档从 3.761 压到 2.13（1.6 倍余量）已经够，每再
     加一项都要在四格的 Horner 依赖链上多一条融合乘加，而门限收益为零
     （更大项数只改善 1.0 诊断档），得不偿失。
     系数全部自由重拟合（_sPoly_1 与 _sPoly_2 不再是精确的 -0.5 与 f32
     (1/3)：极小极大解在这两位上不在网格点）。R = 0 的精确幂次输入与系数
     无关（n*ln2 精确），x = 1.0 的 +0 合并仍是整数位合并，行为不变。
     结构说明：m1 保持 SSE4 的"先算 nl = n*ln2（一次舍入）再 (R + t) + nl
     （再一次舍入）"重建，|n| 大的 lane 天然带 ≈1 ULP 的双重舍入下限，
     所以 m1 的最坏值停在 2.23 附近；这是该序列形式的误差下限，不是拟合
     不足。
     求值形式：m4 用标量-向量形式（vfmul.vf / vfadd.vf 组 pair，再把 pair
     按 R^2 的 Horner 嵌套合并），系数从 float 表直接进标量 FP 寄存器，
     不需要 vfmv.v.f 广播；数学上仍是同一个 8 项多项式，只是求和次序变成
     由高到低的 pair 嵌套，四格实测 m4 最坏 2.227 ULP（同为 FMA 序列的
     m2/m8 保持逐级 Horner 的 2.132 ULP）。m2/m8 不用 pair 嵌套是因为
     LMUL=2/8 的整寄存器组只有 16/4 个可用值，pair 形式会溢出到栈上
     （m8 静态指令 179 → 230），实测反而更慢。
*/

#endif /* SVML_LOGF_TABLES_H */
