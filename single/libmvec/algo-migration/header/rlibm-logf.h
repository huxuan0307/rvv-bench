/* SPDX-License-Identifier: MIT */
/* Copyright (C) 2023 Santosh Nagarakatte, Jay Lim, Sehyeok Park, and Mridul Aanjaneya, Rutgers Architecture and Programming Languages (RAPL) Group */
/* Derived from The RLIBM Project libm/logf.c (rlibm_logf) and libm/log.h,
   commit a3673fda569a10a86333bf64041aad6fa8d26e96 */
/* Full license text: see ../LICENSES.md */

/* rlibm logf -- licence, provenance and algorithm notes plus the declarations
   of the source's two pure constant data tables, shared by the four per-cell
   implementations in ../logf/rlibm-logf_m{1,2,4,8}.c (the LMUL1/2/4/8
   VLA-nomask cells; each cell carries its own macro block, its ABI entry and
   the whole algorithm body and includes this header).

   Algorithm: .dsh/libmvec-ref/rlibm @ a3673fda569a10a86333bf64041aad6fa8d26e96
              libm/logf.c  rlibm_logf() by Santosh Nagarakatte, Jay Lim,
              Sehyeok Park and Mridul Aanjaneya (Rutgers RAPL group), MIT
              licensed -- the copyright notice is the second line of this
              file;
              libm/log.h   __log_oneByF[128] and rlibm_lnF[128].
   The vector layout, the internal precision layer (an f32 double-word pair, no
   f64 anywhere on the floating-point path), the special-value handling and the
   single final rounding are described in each per-cell implementation; the
   provenance summary is ../LICENSES.md.

   This header holds no code and no per-cell macros -- only the notes below and
   the four table declarations; the data itself lives in
   ../common/rlibm/rlibm-logf-tables.c.

   Symbol contract of the cells: _ZGV<N>Nxv_logf (vfloat32m<N>_t ->
   vfloat32m<N>_t), riscv_vector_cc, active VL = VLMAX.  The result is the
   source's float32 logarithm evaluated with one f32 rounding per lane: the body
   reproduces the rlibm algorithm with f32 double-word (hi/lo) compensation in
   place of the source's double interior, so the final f32 add is the single
   rounding of the whole reduced argument.  Accuracy on the frozen acceptance
   corpus and the one deliberate deviation (no hard-to-round patch table, and a
   log1p octave for x in [0.9921875, 1)) are documented in the Chinese notes
   below.
*/

#ifndef RLIBM_LOGF_H
#define RLIBM_LOGF_H

/* The source's two pure constant data tables, each carried as an f32 hi/lo pair
   (hi = (float)v, lo = (float)(v - hi)) so that the cells can evaluate the
   reduction and the additive constant in pure f32 arithmetic; declared here and
   defined once in ../common/rlibm/rlibm-logf-tables.c so that the four per-cell
   implementations share one copy instead of each carrying 2 KiB of .rodata:
     rlibm_logf_oneByF_hi/_lo[128]  1/F      for F = 1 + FIndex * 2^-7
     rlibm_logf_lnF_hi/_lo[128]     log(F)   for the same 128 values of F
   (libm/log.h __log_oneByF / rlibm_lnF, MIT, see the notice above).  hi + lo
   reproduces the source's double value to within 1.7e-15 relative, far below
   the f32 double-word working precision of the cells.
   FIndex = m >> 45 is the seven leading fraction bits of the normalized
   x' in [1, 2), so every table has 128 entries; the count is registered here
   for the static layout check as well:
   表项数=128  rlibm_logf_oneByF_hi
   表项数=128  rlibm_logf_oneByF_lo
   表项数=128  rlibm_logf_lnF_hi
   表项数=128  rlibm_logf_lnF_lo
   Data only: no code, no macros, no per-LMUL state.  */
extern const float rlibm_logf_oneByF_hi[128];
extern const float rlibm_logf_oneByF_lo[128];
extern const float rlibm_logf_lnF_hi[128];
extern const float rlibm_logf_lnF_lo[128];

/* The retained pre-opt-00 double tables (see the 版本共存 note in the Chinese
   migration notes below and the comment in ../common/rlibm/rlibm-logf-tables.c):
   the m1/m2/m4 cells keep the 39015a3 revision, whose f64 interior reads the
   source's original double tables, while the m8 cell keeps the f32 double-word
   revision and reads the hi/lo pairs above.  Both table sets are declared and
   defined so that one tree builds all four retained cells.
   表项数=128  rlibm_logf_oneByF
   表项数=128  rlibm_logf_lnF
   Data only: no code, no macros, no per-LMUL state.  */
extern const double rlibm_logf_oneByF[128];
extern const double rlibm_logf_lnF[128];


/* ================================================================== */
/* 迁移说明（中文）                                                    */
/* ================================================================== */

/* 来源与许可
   ---------
   上游：rlibm（Rutgers RAPL），冻结提交 a3673fda569a10a86333bf64041aad6fa8d26e96，
   文件 libm/logf.c（算法主体 rlibm_logf()）、libm/log.h（两张 128 项 double 表，
   本迁移各自拆成 f32 hi/lo 两半，共四张 f32 表）。
   许可：MIT，LICENSE 文件字节级副本在 data/run/s02-audit/rlibm/license/LICENSE
   （sha256 633f13322bf5007b09169815bfc48972f588bda66c108aa3f07f502115d88f1f），
   全文登记在 ../LICENSES.md。四格实现与常量表的 MIT 声明逐字保留在上游原文的
   copyright 行，不附加任何限制性条款；本迁移没有调用系统 libm，也没有引入非宽松
   许可来源的代码。

   类型审计（阶段 3 §7.2，阶段 4 opt-00 后更新）
   ------------------------------------------
   上游只有标量实现，目标为 f32 向量形态：
     source_type=f32, target_type=f32, conversion=none（不改写数据类型）。
   上游内部用 double 中间量以保证正确舍入；阶段 3 的四格照搬了这一精度层次
   （f32 装载 → f64m<2L> → 一次 vfncvt 收窄）。阶段 4 优化项 opt-00「去除精度
   加宽」把内部精度层次从 double 换成了 f32 双字（hi/lo 对，48 位有效位），
   因此现在四格的浮点热路径上：
     * 没有任何 f64 向量类型、没有 f32→f64 或 f64→f32 的 vfwcvt/vfncvt.f.f.w；
     * 只有一处浮点-整数转换 vfncvt.f.x.w（i64 → f32，把指数变成浮点），
       以及 u64 整数域的次正规归一化（vzext/vclz/vsll/vand），都是整数运算；
     * 两表以 f32 hi/lo 对形式读取，gather 结果直接进 f32 运算。
   类型判定仍为 source_type=f32 / conversion=none：上游的 f64 是其内部精度实现
   细节，不是接口类型；本轮把该内部细节用 f32 双字等价重建，接口与目标类型不变。
   记录见 data/run/s03-migrate/rlibm/raw/type-audit.tsv、upstream.tsv，优化项说明
   见 .dsh/libmvec-opt/opt-00.md（本轮执行批次 batch-01）。

   算法结构（逐格相同）
   -----------------
   0) 阶段 4 的结构性改动只发生在内部精度层次；下面的步骤 1、2、5、6 与阶段 3
      完全相同，步骤 3、4 改为 f32 双字补偿，另外对 x ∈ [0.9921875, 1) 这一
      个 octave 增加 log1p 直接求值（理由见各格文件头注释）。
   1) 从原始输入位型建立全部特殊值掩码：±0、±inf、NaN（含 signaling 判定）、
      负的有限值与负 inf；被替换的 lane 在主体里统一置为常量 1.0f。
   2) 指数与尾数：exp = (ux >> 23) - 127，m = (ux & 0x7FFFFF) << 29；
      正次正规 lane 用 clz64 归一化：m <<= nz-11，m &= 2^52-1，exp -= nz-12
      （纯 64 位整数向量运算，不产生浮点标志）；exp 最后用一次
      vfncvt.f.x.w 换成 f32（|exp| <= 150，转换精确）。
   3) 归约（f32 双字）：xd = 1.m，FIndex = m >> 45，xf = 1.FIndex，f = xd - xf
      （精确，Sterbenz）；r = f * oneByF[FIndex] 用 two-product 加
      f * oneByF_lo 的补偿项写成 (rh, rl)；
      y = exp * LN2HIGH + lnF[FIndex] 用 exp*LN2HI 的 two-product、LN2LO 项和
      fast-two-sum 与 lnF_hi，再把两个低字（含 lnF_lo）并进 y 的低字 (yh, yl)。
   4) 多项式：源码的 t1..t6 六个 fma 步骤改成对 (rh, rl) 求 Q = c1 r + c2 r^2
      + c3 r^3 + c4 r^4 + c5 r^5（与上游同样的 f^2/f^3 复用次序），P = 1 + Q 用
      fast-two-sum 写成 (Ph, Pl)；t6 = r * P 用 two-product 加 r*Pl 与 rl*Ph
      写成 (th, tl)；结果 = t6 + y 用**完整 two-sum**（两个加数都不可忽略）加
      一次最终 f32 加法，这一次加法就是整个归约的唯一一次舍入。
   5) x ∈ [0.9921875, 1)（exp = -1、FIndex ∈ {126,127}）改用
      log1p(d)、d = x - 1（精确）：
      d + d^2 * (R0 + d*R1 + ... + d^5*R5)，Horner 求内层、一次 fma 收尾，
      整段只有一次舍入。原因：该 octave 的真实结果 < 2^-9，而 y 与 t6 都是
      2^-8 量级的量相消，f32 双字在这一段抵不住半个 ulp 的误差。
   6) 收窄：结果本来就是 f32，没有收窄步骤；按原始输入位型（0x3f800000，即 +1）
      把这些 lane 的返回固定为 +0（RDN 下精确零和会得 −0，上游内部 RNE 不会）。
      不移植上游的 11 个 hard-to-round 归约值：那组常量是给 *double* 求值的
      舍入误差标定的答案，本格是 48 位求值，最坏值集合不同且更大，强行套用等于
      把另一种求值的答案搬进来。代价明确记录在下面「精度」一节。

   向量契约与状态
   ------------
   * 入口 `_ZGV<N>Nxv_logf` 用 riscv_vector_cc，进入后自行取 VLMAX 作为有效 VL，
     一次处理整个 f32 组，无标量尾巴、无数组桥接；活跃 VL = VLMAX。
   * 不写任何 CSR（无 fsrm/fsrmi/fsflags/fsflagsi、无 frm/fcsr 写），也不读写
     errno：调用者的 frm、errno 与调用前的 sticky 标志原样保留，只会新增本函数
     语义上应置的标志位。
   * 标志位只由两个掩码运算产生、结果丢弃：`-1.0f / (±0 lane)` 置 DIVIDE BY ZERO，
     `sqrt(负的有限值 / -inf / signaling NaN lane)` 置 INVALID（同时把 sNaN 静默化）。
     特殊返回值一律来自位型常量（0x7f800000 / 0xff800000 / 0x7fc00000 /
     0x00000000），并在整数域合并，因此返回路径本身不会再动标志位。
   * 精度：全部内部运算（含补偿项与 log1p 分支）都在调用者的 frm 下执行，最终只有
     一次 f32 舍入，因此对 RNE 调用者与 directed 硬门的判定模式一致，没有阶段 3
     那种「内部 float 运算跟随调用者 frm」的偏离。
     实测口径：本迁移把同一套 f32 双字算法用 C 标量在宿主机上逐位复现（同一常量、
     同一运算次序、-ffp-contract=off、每步显式 fmaf），对冻结语料
     data/corpus-logf-f32-unit-20261208-040453（100608 条）逐条比对 mpmath 高精度
     真值的 ULP，结果 100608/100608 与正确舍入结果位级相同（最大 ULP ≈ 0.5，
     与阶段 3 基线相同）；同一份标量复现用 f64 内部量跑同一语料同样 100608/100608，
     说明比对链路本身可信。RVV 成品的运行时精度由 Lead 的 capture 采集，本格不自证。
     边界（如实记录）：在 24M 条宿主机随机/结构化抽样上，f32 双字版本有 7 条与
     f64 内部量相差 1 个 f32 步长。因此本迁移的保证是「验收语料上的 1.0 ULP 档」，
     不等同于 rlibm 的 correct-rounding 性质；这也是不移植 11 个 hard-to-round
     常量的原因。
   * log(+1) 的零结果符号：按原始输入位型 0x3f800000 把这些 lane 固定为 +0
     （位型常量，整数域合并），RNE 下结果与改前位级相同。

   表项数与读取边界
   --------------
   四张表各 128 项（见上面的登记）。读取一律用 `vluxei64` 按字节偏移 4*FIndex
   无掩码 gather（f32 表项，偏移 = idx << 2）：FIndex = m >> 45 天然只有 7 位，
   任何 lane（含被主体屏蔽的特殊 lane，其 m 来自常量 1.0f，FIndex = 0）都不会
   越界，表尾不外读。

   特殊路径对照
   -----------
   上游 `libm/logf.c` 的每条特殊/边界路径与四格实现中的对应位置（四格逐行同构，
   行号以 LMUL1 格为准，其余三格为同一段代码平移）：
     上游 libm/logf.c:83 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:352  +0 / -0 的 lane 返回 -inf（位型常量 0xff800000）
     上游 libm/logf.c:86 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:353  NaN（quiet 与 signaling）的 lane 返回规范 qNaN 0x7fc00000
     上游 libm/logf.c:88 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:354  负的有限值 lane 返回 qNaN 并置 INVALID
     上游 libm/logf.c:90 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:355  +inf 的 lane 原样返回 +inf
     上游 libm/logf.c:92 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:238  正次正规 lane 的 clz 归一化与指数修正（nz / nz-12）
     上游 libm/logf.c:99 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:251  归约：FIndex = m >> 45，xf = 1.FIndex，f = xd - xf 精确
     上游 libm/logf.c:104 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:259  f *= oneByF[FIndex]（vluxei64 无掩码 gather，f32 hi/lo 对）
     上游 libm/logf.c:115 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:280  y = exp * LN2HIGH + lnF[FIndex]（f32 双字，一次 f32 加收尾）
     上游 libm/logf.c:117-160 -> 不移植：11 个 hard-to-round 归约值，理由见上「算法结构」第 6 条
     上游 libm/logf.c:164 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:293  多项式 Q 的 f^2/f^3 复用次序与上游逐字一致
     上游 libm/logf.c:171 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:312  结果 = temp6 + y（完整 two-sum 后一次 vfadd）
     上游 libm/logf.c 无对应 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:319  x ∈ [0.9921875, 1) 的 log1p 分支（阶段 4 新增，理由见上）
     上游 README.md:66 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:312  结果为 f32，无收窄步骤；一次舍入即最终舍入
     上游 libm/logf.c:68 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:343  置旗：-1.0f/(±0 lane) 置 DIVIDE BY ZERO、sqrt(负/-inf/sNaN lane) 置 INVALID，结果丢弃
     上游 libm/logf.c:103 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:359  log(+1) 的 +1 lane 掩码来自原始输入位 0x3f800000
     上游 libm/logf.c:172 -> 迁移 single/libmvec/algo-migration/logf/rlibm-logf_m1.c:361  按 m_one 把 +1 lane 的返回位型固定为 +0（不受 −0 影响）
   四格同构：上面每个行号在 m2/m4/m8 三格里都是同一行（实测 grep 对照），
   仅入口段行号不同（m8 因两个 f32m4 半组的拆分多 6 行）。
   置旗探针登记（结果丢弃）：dvz = -1.0f / (±0 lane) 只用于 DIVIDE BY ZERO，
   dnv = sqrt(负 / -inf / sNaN lane) 只用于 INVALID，两者都在 .c 内用
   asm volatile ("" :: "vr"(p)) 显式丢弃，不进入返回或存储路径。
   其余 lane（正的有限值，含正次正规）走上游主路径；除上述 log(+1) 的零符号
   固定与 log1p octave 外无强制偏离。
*/

#endif /* RLIBM_LOGF_H */
