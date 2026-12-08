/* SPDX-License-Identifier: BSL-1.0 */
/* Copyright (C) 2010-2025 Naoki Shibata and contributors */

/* sleef_u35 的 f32 logf（上游 xlogf，SLEEF u35 档，声明误差 <= 3.5 ULP）在 RVV
   上的迁移头文件：供 logf/sleef_u35-logf_m{1,2,4,8}.c 四个 VLA-nomask 格共用。
   每格是一个自包含翻译单元，只共用本头文件的许可/来源说明、常量表下标与
   common/sleef_u35/sleef_u35-logf-tables.c 里的纯常量表，不共用任何核心实现。

   上游来源
   --------
   仓库根 .dsh/libmvec-ref/sleef，commit 7623d6cfa2712462880fa63a4d0f0b5f775d1a83。
   实现 src/libm/sleefsimdsp.c:1277 EXPORT CONST vfloat xlogf(vfloat d)，取非
   ENABLE_AVX512F 的 RVV 分支（src/arch/helperrvv.h 只定义 CONFIG 1/2/7-11，
   不定义 ENABLE_AVX512F）。类型来源为 f32 原生实现（同源 f64 xlog 在
   src/libm/sleefsimddp.c:1358），故 type_source=f32、conversion=none，
   迁移中不出现任何 f64 运算或 f64 运行时调用。

   许可
   ----
   Boost Software License 1.0（上游 LICENSE.txt 首行，实测 sha256
   c9bff75738922193e67fa726fa225535870d2aa1059f91452c411736284ad566），
   版权声明见上游 src/libm/sleefsimdsp.c:1。本头文件、常量表与四个实现格均在该
   许可下交付；完整许可正文随本目录的 COPYING.BSL-1.0 一同分发（与上游
   LICENSE.txt 逐字节相同）。

   上游算法（非 ENABLE_AVX512F 分支，逐语句映射）
   ----------------------------------------------
     o  = d < SLEEF_FLT_MIN;
     d  = o ? d * 2^64 : d;
     e  = vilogb2k(d * (1.0f/0.75f));
     m  = vldexp3(d, -e);
     e  = o ? e - 64 : e;
     x  = (m - 1) / (1 + m);
     x2 = x * x;
     t  = 0.2392828464508056640625f;
     t  = t * x2 + 0.28518211841583251953125f;
     t  = t * x2 + 0.400005877017974853515625f;
     t  = t * x2 + 0.666666686534881591796875f;
     t  = t * x2 + 2.0f;
     x  = x * t + (0.693147180559945286226764f) * (float) e;
     x  = +inf  if d == +inf;
     x  = NaN   if d < 0 or isnan(d);
     x  = -inf  if d == 0;

   vmla 在 helperrvv.h 的 ENABLE_FMA_SP 下是 vfmadd（融合乘加），四格逐项保持
   上游的融合/非融合选择与运算次序。vilogb2k_vi2_vf（sleefsimdsp.c:293）就是
   ((bits(d) >> 23) & 0xff) - 0x7f 的位域读取；vldexp3_vf_vf_vi2
   （sleefsimdsp.c:335）就是 reinterpret(int_add(reinterpret_i(d), q << 23))，
   没有指数钳位。两者都是整数运算，所以本内核没有 f64 中间量，opt00 档为
   f32-full。

   浮点异常旗标契约（与 mpfr_accuracy.py 的 logf 定向判据一致）
   ----------------------------------------------------------
   log(+0) 与 log(-0) -> -inf 且置 DZ；负有限数与 -inf -> qNaN 且置 NV；
   signaling NaN -> qNaN 且置 NV；quiet NaN 与 +inf -> 原值语义且不置旗标；
   log(1) -> 精确 +0 且不置旗标；其余正有限数 -> 仅置 NX。迁移后不出现
   OF/UF/NX 之外的意外旗标：上游对 d >= 1.5*2^127 的 4/3 乘法会溢出成 +inf
   并置 OF|NX，本迁移用大数半值归约消除该 OF（见「特殊路径对照」第 3 行），
   数值结果与上游逐位相同。

   向量结构
   --------
   每格一个入口 _ZGV{L}Nxv_logf，VLA-nomask 契约：入口内取
   __riscv_vsetvlmax_e32m{L}() 作为 vl，忽略调用方传入的 vl，不读写 CSR、
   不写 errno、不改变调用方 frm。四格各自用本 LMUL 的类型（m1/m2/m4/m8 对应
   vfloat32m{L}_t 与 vbool32/16/8/4_t），各自静态命名核心函数，不互相调用，
   也不把较窄格拼成较宽格。上游没有可复用的循环体（单趟全向量运算），所以每格
   都是整幅宽度的直接实现。

   常量表
   ------
   上游 xlogf 没有分段查表，只有标量常量；这些常量构成本来源唯一的共用数据：
   common/sleef_u35/sleef_u35-logf-tables.c 里的纯 f32 数组
   sleef_u35_logf_c[10]，常量数=10，无代码、无状态、运行时不做浮点运算。
   每项写成与上游逐位相同的十六进制 f32 字面量，并在注释里保留上游的十进制
   写法。下标枚举见本文件末尾。常量表内容与上游的顺序一一对应：

     T4 = 0.2392828464508056640625f       多项式最高次系数
     T3 = 0.28518211841583251953125f
     T2 = 0.400005877017974853515625f
     T1 = 0.666666686534881591796875f
     T0 = 2.0f                            Horner 末项
     LN2 = 0.693147180559945286226764f    ln 2（f32 收窄）
     FOUR_THIRDS = 1.0f/0.75f             范围归约用 4/3
     TWO64 = (float)(INT64_C(1) << 32) * (float)(INT64_C(1) << 32)
     HALF = 0.5f                          大数半值归约用（迁移新增，见对照表）
     ONE = 1.0f                           (m - 1) / (1 + m) 的两个 1

   特殊路径对照
   ------------
   下表逐条给出上游语句与迁移位置。迁移位型常量一律用 0x7f800000（+inf）、
   0xff800000（-inf）、0x7fc00000（qNaN）、0x00000000（+0）与
   0x00400000（qNaN 静默位），不使用 INFINITY/NAN 等宏，也不依赖浮点常量收窄
   生成特殊值。所有「迁移」列指向 m1 格，四格的语句行号完全一致。

   | 上游 | 迁移 | 内容与偏离说明 |
   | --- | --- | --- |
   | 上游 src/libm/sleefsimdsp.c:1281 | 迁移 logf/sleef_u35-logf_m1.c:64 | o = d < FLT_MIN。迁移用整数位型比较 mag < 0x00800000（=SLEEF_FLT_MIN，src/common/misc.h:60）判定，等价且不产生浮点异常；比较结果同时用作 DZ 之外的次正规缩放掩码。 |
   | 上游 src/libm/sleefsimdsp.c:1282 | 迁移 logf/sleef_u35-logf_m1.c:70 | 次正规 lane 乘 2^64。迁移改为掩码乘法（_mu）：整幅无条件乘会让正规大数的 lane 溢出并置 OF|NX，而契约只允许 NX；次正规乘 2 的幂本来就是精确的，被掩掉的 lane 的旗标因此不被改动。数值结果与上游逐位相同。 |
   | 上游 src/libm/sleefsimdsp.c:1283 | 迁移 logf/sleef_u35-logf_m1.c:83 | e = vilogb2k(d * (1.0f/0.75f))。对 d >= 1.5*2^127 上游乘积溢出成 +inf，指数域 0xff 使 vilogb2k 得 128，恰好等于数学上 floor(log2(d*4/3))，所以 e 正确而 OF 是虚假旗标。迁移让 d >= 2^126 的 lane 改在精确的 d/2 上取 4/3 乘积并把指数偏置改为 0x7e（相当于 e_h + 1），m 与 e 与上游逐位相同（对照第 4 行）。 |
   | 上游 src/libm/sleefsimdsp.c:1284 | 迁移 logf/sleef_u35-logf_m1.c:100 | m = vldexp3(d, -e)：上游是指数位域的加法 reinterpret(int_add(reinterpret_i(d), q << 23))。迁移把「基位型」与「指数 q」同时按 lane 选择（普通 lane 取 d 与 -e，半值 lane 取 d/2 与 -(e-1)），再用一次 32 位模加法完成，得到同一位型。整数运算，无旗标。 |
   | 上游 src/libm/sleefsimdsp.c:1285 | 迁移 logf/sleef_u35-logf_m1.c:103 | e = o ? e - 64 : e。同样是掩码合并，整数运算。 |
   | 上游 src/libm/sleefsimdsp.c:1292 | 迁移 logf/sleef_u35-logf_m1.c:125 | x = (m - 1) / (1 + m)：分子分母都用常量表的 ONE，除法照上游一次 vfdiv，未做任何倒数近似替换。 |
   | 上游 src/libm/sleefsimdsp.c:1295 | 迁移 logf/sleef_u35-logf_m1.c:127 | 五次 Horner 链（T4..T0）：vmla 保持 ENABLE_FMA_SP 的融合语义，逐项对应 vfmadd_vv。 |
   | 上游 src/libm/sleefsimdsp.c:1302 | 迁移 logf/sleef_u35-logf_m1.c:133 | x = vmla(x, t, ln2 * (float)e)：ln2 先乘 (float)e 再融合进 x*t，次序与上游一致；整数到浮点用 vfcvt_f_x_v（vcast_vf_vi2 的 RVV 实例）。 |
   | 上游 src/libm/sleefsimdsp.c:1303 | 迁移 logf/sleef_u35-logf_m1.c:172 | d == +inf -> +inf：迁移在算术前把所有非「正有限非 1」lane 折叠成精确的 1.0，其内核路径全程精确、不置旗标，再由 0x7f800000 位型写回 +inf。 |
   | 上游 src/libm/sleefsimdsp.c:1303 | 迁移 logf/sleef_u35-logf_m1.c:186 | +inf 与 quiet NaN 不置旗标，signaling NaN 与负操作数置 NV：由只在本组 lane 生效的专用探针产生，其操作数为 inf * 0（NV），结果丢弃，绝不进入输出路径。 |
   | 上游 src/libm/sleefsimdsp.c:1304 | 迁移 logf/sleef_u35-logf_m1.c:171 | d < 0 或 isnan(d) -> qNaN：迁移用 0x7fc00000 位型写回；负 lane 集合取「符号位为 1 且非零」（含 -inf、负有限数与负 NaN），NaN lane 集合取指数全 1 且尾数非 0。qNaN 静默、sNaN 置 NV 由 0x00400000 静默位区分。 |
   | 上游 src/libm/sleefsimdsp.c:1305 | 迁移 logf/sleef_u35-logf_m1.c:185 | d == 0 -> -inf 且置 DZ：结果用 0xff800000 位型写回；DZ 由只在本组 lane 生效的专用探针（1.0 / 0.0）产生，结果丢弃。±0 都落在这条路径上，均置 DZ，不置 NV。 |
   | 上游 src/libm/sleefsimdsp.c:1292 | 迁移 logf/sleef_u35-logf_m1.c:173 | log(1) 为精确 +0：内核路径在 m == 1 时全程精确（x = 0、Horner 各项精确），迁移再把位型钉成 0x00000000，保证任何舍入方式下都是 +0 且不置旗标。 |

   置旗探针登记（结果丢弃）
   ------------------------
   四格的置旗探针共三个，都由「只对目标 lane 生效的掩码浮点运算」产生，结果
   不参与任何数值或输出路径，仅用 asm volatile("" :: "vr"(x)) 阻止被优化删除。
   下表每行给出探针名、置旗来源与处置，每行都写明「结果丢弃」：

   | 探针 | 置旗来源（掩码运算，只对目标 lane 生效） | 处置 |
   | --- | --- | --- |
   | flag_dz | 1.0f / (±0.0f)，掩码为 d 的零 lane，命中 log(±0) = -inf 的 DZ 判据 | 结果丢弃，asm volatile("" :: "vr"(flag_dz)) |
   | flag_nv | (+inf) * 0.0f，掩码为负有限数、-inf 与 signaling NaN，命中 NV 判据 | 结果丢弃，asm volatile("" :: "vr"(flag_nv)) |
   | flag_nx | T4 * T4（T4 = 0x1.ea0d20p-3f，尾数为奇数），掩码为正有限、非零、非 1.0 的 lane；尾数为奇数的 m 第一次乘就舍入，m = 1.0（2 的幂输入）时第二次乘积需 43 位有效位而必然舍入 | 结果丢弃，asm volatile("" :: "vr"(flag_nx)) |

   这三个探针名在四格的 .c 里只出现在声明行、asm volatile 丢弃行与
   sleef_u35-logf_m1.c:122 的中间量 nx1 上（nx1 只喂给 flag_nx）；数值路径里
   没有任何变量由它们派生。内核在 2 的幂输入上本身是精确的（m = 1.0），
   flag_nx 因此补上契约里「正有限非 1 必置 NX」的那一半：乘积只落在
   [0.03, 0.4]，四格都不会溢出或下溢，掩码外的 lane 用精确的 1.0 * T4 顶替。
   注意 flag_dz 由 vfrdiv_vf 产生，不在
   s3_precheck.py 自动识别的置旗产生器集合（vfmul/vfadd/vmul/fadd/fmul）内，
   故此处按实际语义手工登记。

   其它偏离
   --------
   除上表四类（掩码化次正规缩放、大数半值归约、特殊 lane 折叠 + 位型写回、
   置旗探针）之外没有其它偏离：常量逐位相同、Horner 次数与次序相同、除法仍是
   一次 vfdiv、归约区间与 m 的定义相同、没有查表、没有 f64、没有 CSR/errno 写入。
   掩码化掩掉的只是被折叠 lane 的旗标副作用，不改变任何 lane 的输出位型。 */

#ifndef SLEEF_U35_LOGF_H
#define SLEEF_U35_LOGF_H

/* 共用常量表下标（顺序 = 上游出现顺序，见上方「常量表」）。 */
enum sleef_u35_logf_const_index
{
  SLEEF_U35_LOGF_T4 = 0,          /* 0.2392828464508056640625f */
  SLEEF_U35_LOGF_T3,              /* 0.28518211841583251953125f */
  SLEEF_U35_LOGF_T2,              /* 0.400005877017974853515625f */
  SLEEF_U35_LOGF_T1,              /* 0.666666686534881591796875f */
  SLEEF_U35_LOGF_T0,              /* 2.0f */
  SLEEF_U35_LOGF_LN2,             /* 0.693147180559945286226764f */
  SLEEF_U35_LOGF_FOUR_THIRDS,     /* 1.0f/0.75f */
  SLEEF_U35_LOGF_TWO64,           /* 2^64 */
  SLEEF_U35_LOGF_HALF,            /* 0.5f */
  SLEEF_U35_LOGF_ONE,             /* 1.0f */
  SLEEF_U35_LOGF_CONST_COUNT      /* 常量数=10 */
};

extern const float sleef_u35_logf_c[SLEEF_U35_LOGF_CONST_COUNT];

#endif /* SLEEF_U35_LOGF_H */
