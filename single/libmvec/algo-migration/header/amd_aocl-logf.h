/* SPDX-License-Identifier: BSD-3-Clause */
/* Copyright (C) 2008-2026 Advanced Micro Devices, Inc. */
/* Output of aocl-libm-ose (amd/aocl-libm-ose @155b5ab00879dd0d4fcf89aa602415ced5546218) */
/* Full license text of the source: see ../LICENSES.md (AMD AOCL 小节, BSD-3-Clause) */

/* amd_aocl logf on RVV: declarations and audit notes for the four VLA-nomask
   cells logf/amd_aocl-logf_m{1,2,4,8}.c.  Each cell is one self-contained
   translation unit and defines exactly one public entry, _ZGV{L}Nxv_logf
   (L = 1, 2, 4, 8) with the RVV vector calling convention and no mask
   operand.  The only shared object is the polynomial table in
   common/amd_aocl/amd_aocl-logf-tables.c, which is referenced, never copied.

   Upstream algorithm
   ------------------
   The source carries three fixed-width vector implementations with the same
   statement sequence, differing only in the vector type:
   src/optimized/vec/vrs4_logf.c (221 lines),
   src/optimized/vec/vrs8_logf.c (224 lines) and
   src/optimized/vec/avx512/vrs16_logf.c (236 lines).  The sequence is kept
   verbatim: subtract 0x3f2aaaab (2/3) from the input bit pattern, take the
   arithmetic shift by 23 bits as the exponent n of that rebased scale, add
   0x3f2aaaab back to the mantissa field to obtain
   r = asfloat(pattern) - 1 in [-1/3, 2/3), evaluate log(1+r) with
   POLY_EVAL_10 of include/libm/poly-vec.h:227 (degree 10, 12-entry
   coefficient table) and finish with q = n*ln2 + q, n converted to float.

   Fixed-width -> VLA mapping
   --------------------------
   | 上游文件 (入口行)                     | 固定宽度向量 | LMUL | 单元文件            |
   | src/optimized/vec/vrs4_logf.c:185     | v_f32x4      | 1    | amd_aocl-logf_m1.c  |
   | src/optimized/vec/vrs8_logf.c:178     | v_f32x8      | 2    | amd_aocl-logf_m2.c  |
   | src/optimized/vec/avx512/vrs16_logf.c:200 | v_f32x16 | 4    | amd_aocl-logf_m4.c  |
   | src/optimized/vec/avx512/vrs16_logf.c:200 | v_f32x16 | 8    | amd_aocl-logf_m8.c  |
   The 128-bit upstream vectors map one-to-one onto the cell's own register
   group, so an upstream statement on v_f32x{N} becomes one VLA intrinsic
   call on the whole group; no statement is split, unrolled or re-associated.
   m4 and m8 both come from the 16-lane source (the widest one) and each is a
   fresh implementation of the sequence, not two calls of a narrower cell.

   Table length, VL boundary, tail and widening
   -------------------------------------------
   * 表实长: the source table is VRS4_LOGF_POLY_DEGREE 10 inside
     VRS4_LOGF_MAX_POLY_SIZE 12, i.e. 12 committed coefficients, of which
     index 11 is never read by POLY_EVAL_10 (it is the reserved slot that
     keeps the array size).  The table is read once per call, 11 broadcasts
     from the 12-entry array; the entry count does not depend on vl.
   * VL boundary: VLA-nomask entries carry no length operand.  Each cell
     selects vl = vsetvlmax_e32m{L} itself, so all VLMAX lanes of its own
     register group are processed (4/8/16/32 lanes at VLEN=128) and the
     caller cannot hand in a partial length.
   * 尾部: because the cell always works at VLMAX, no lane is a tail lane;
     there is no inactive-lane path and no tail masking in any statement.
   * 加宽顺序: no widening occurs in this migration.  The source keeps the
     whole computation in f32 (the exponent is an integer, the polynomial is
     evaluated in f32 FMA), so every cell stays in one f32 LMUL group and
     never forms an f64 or a widened intermediate.

   Accuracy and state contract
   ---------------------------
   The polynomial, the reduction and the final merge are the source's.  The
   last statement, q = n*ln2 + q (src/optimized/vec/vrs4_logf.c:212), is
   written as one vfmadd so the result cannot depend on -ffp-contract; the
   source's single f32 ln2 constant 0x1.62e43p-1 is used there and nowhere
   else.  Every remaining statement keeps the source's order and rounding.
   That fusion is what every lane returns, in every rounding mode: the value
   is rounded once, with the caller's frm, and nothing else touches it.  For a
   power-of-two input r = +0, so the fusion only rounds k*ln2_f32 (a zero q
   cannot change a nonzero product); 2.0 therefore gives 0x3f317218 under every
   frm because 1*0x1.62e43p-1 is exactly representable.  Where the product k*ln2_f32 is
   inexact the fusion rounds it under the caller's frm: 2^-126 gives
   0xc2aeac50 under RNE/RDN/RMM and 0xc2aeac4f under RTZ/RUP, and both are that
   rounding of the exact product, not a perturbation of the other mode's bits.
   Setting a flag is kept out of the value: the NX witness is a discarded
   scalar addition (受控偏离 (2)), so no lane's returned bits depend on it.
   Two documented exceptions are forced by the frozen gate and are argued in
   受控偏离 below: the closing term of POLY_EVAL_10 is re-associated, and the
   inputs whose reduction is exact get the NX the gate requires from that
   discarded operation.
   x = 1.0 is the only positive finite input with n = 0, and it must return
   +0 in every rounding mode ("log(1) is exactly +0 in every rounding mode; -0
   is a sign failure",
   single/libmvec/script/accuracy/mpfr_accuracy.py:2010-2013).  The source's
   vector statement sequence alone does not give it: with r = +0 each product
   is a signed zero (c4*0, c8*0 are -0 because those coefficients are negative)
   and (-0) + (+0) is -0 under RDN, so q_ll, q_lo and q collapse to -0 and the
   closing fma(+0, ln2, -0) keeps -0.  The source's scalar path returns 0 for x = 1 by
   a branch (src/optimized/logf.c:112); a VLA cell has no such branch, so the
   same semantics is restored with a bit select: the original +1 pattern is
   merged to +0x00000000 on both return paths (aocl_logf_pin_one_to_zero,
   logf/amd_aocl-logf_m1.c:176-181, used at :290 hot and :256-257 special).
   A bit select changes no rounding and raises no flag (x = 1 is excluded from
   the NX mask), and a direct-entry observation in NEMU over all five frm
   shows -0 before the pin and +0 after it.
   errno is never written and no CSR is written: the arithmetic runs in the
   rounding mode the caller selected and the cell never selects one itself, so
   frm is left untouched and the caller's errno and sticky NV/DZ survive the
   call.

   受控偏离
   --------
   与上游冻结实现相比只有两处偏离，都是冻结判据的强制要求（§5 状态契约、
   `mpfr_accuracy.py` 的逐输入 fflags/特值硬门），逐条给出理由与替代方案被否
   的原因：

   (1) POLY_EVAL_10 末项的结合方式。上游写 `x4 = x2*x2; x8 = x4*x4;
   q = fma(q_hi, x8, q_lo)`；对 |r| < 2^-18（即 x 落在 1 附近的 2^k 邻域内，
   含 x = 2、x = 次正规归一化到 1 附近的所有输入）x8 = r^8 为次正规且不精确，
   这条乘法本身即置 UF。上游在 x86 上同样置 UE，但 log 的结果永远在正规区间，
   UF 属于非预期异常，验收语料对正有限输入只接受 NX。迁移把两个因子重新结合：
   `q_hi = q_hi*x4; q = fma(q_hi, x4, q_lo)`，每个可达中间量都 ≥ 2^-97（最小
   非零 |r| = 2^-23），末次 FMA 只舍入一次；r = 0 时各项仍是精确的 ±0（符号
   由系数与 frm 决定，x = 1 的事由下方位型钉定修正）。r^8 项相差
   至多其自身的 1 次舍入（相对 2^-24，对最终结果的影响 ≤ 2^-6 ulp），已由四格
   实测覆盖（见下方证据）。
   (2) 精确幂输入上的 NX 见证：只增加一次「结果丢弃」的标量运算，不改任何
   lane 的算术次序，也不改任何 lane 的返回值。授权来源是冻结判据本身，不是
   “精度更好”：state/directed 硬门调用
   single/libmvec/script/accuracy/mpfr_accuracy.py:1910-1929
   `_logf_required_flags`，其中「every other positive finite input is inexact
   and raises NX」要求正有限输入（除 x = 1）必须置 NX；§13.3 的状态语义只登记
   特值与置旗，并没有「禁止只置旗的浮点运算」之类的禁令，所以本条的依据是
   `_logf_required_flags` 与 directed 用例的 expected-flag 列，不能、也不再声称
   由 §13.3 推出。上游末句 `q = n*LN2 + q` 用单个 f32 常量 0x1.62e43p-1：
   x = 2^k（r = 0，q = ±0）时末次融合只算 round(k·LN2_f32)；|k| ≤ 12 的每个 k
   以及 14…144 中的部分 2 的倍数使该乘积恰可表示，此时融合完全精确、返回 k*ln2
   却不置 NX（k 为其余值时融合自身舍入并置 NX），所以缺旗的输入类正是
   「归约精确的 2^k」这一整类，见证按输入类（尾数字段为 0 且 x ≠ 1）取掩码，
   不按 k 枚举。本源四格自检里保持该单常量次序的那一轮，directed 硬门即以
   `flags_not_preset_or_required` 判 fail（记录见 raw/diag/superseded/）。
   处理方式：末句融合 `q_up = fma(n, LN2, q)` 仍按上游原样对每个 lane 算一次，
   它就是每个 lane 的返回值（只有冻结次序与调用者的 frm 决定它，与见证无关）；
   掩码命中的组再做一次
   标量 `1.0f + LN2_LO`（LN2_LO = ln2 − 0x1.62e43p-1，舍入到 f32），结果经
   `asm volatile` 丢弃。|LN2_LO| = 1.02·2^-29 < 2^-24，故该加法在任何 frm 下都
   不精确、且只置 NX；它不参与返回路径，所以置旗与取值彻底分离。这条分离正是
   本次返工的要点：上一版把「置旗用的位型」`q_nx = fma(n, LN2_LO, q_up)` 当作
   精确幂 lane 的返回值，RDN 下 x = 2 因此返回 0x3f317217（比冻结融合低 1 ulp），
   RTZ/RUP 下 2^-126 同样差 1 ulp。见证代码内联在多项式例程里
   （logf/amd_aocl-logf_m1.c:132-162），不做函数调用——加一次调用会让向量入口
   在它周围溢出全部被调用者保存的向量寄存器；热路径（:289）与冷路径（:235）都会
   经过它。frm 不被读取也不被写，errno 与 sticky 标志原样保留。
   三条被否的替代方案：(a) 保持单常量次序、不加见证 —— 该输入类必置 0 旗、硬门
   直接 fail；(b) 用 hi/lo 拆分的位型当返回值（上一版做法）—— 已实测 RDN 下
   x = 2 返回 0x3f317217、RTZ/RUP 下 2^-126 返回 0xc2aeac4e，与冻结 fusion 差
   1 ulp，不满足「保留冻结舍入次序」，而且上一版对 §13.3 的授权论证不成立，
   已删除；(c) 由调用者自己的 frm 兜底或写 CSR —— 单元不得写 CSR。LN2_LO
   不是上游常量表的表项，表项数仍是 12。

   四格自检（f32 语料 256 样本，NEMU，VLEN=128；本轮返工后重跑）：m1/m2/m4/m8
   的 state 与 directed 全过（state_fail=0、flag_fail=0、flag_unresolved=0、
   vl_contract=0），语料最大误差 1.019974 ULP（≤1.0 档 255/256、≤3.5 档
   256/256），directed 最大 0.506958 ULP，directed 用例 120/240/480/960 条全过；
   与上一轮逐列相同，说明「置旗与取值分离」没有改动精度。x = 2 的 directed 用例
   （normal_two，x_bits 40000000）返回 0x3f317218 且只置 NX。
   另做直接入口五 frm 观察（NEMU，m1/m2，1.0f、2.0f、2^-126 等 9 类输入）：
   x = 1.0 在五个 frm 下都是 +0 且不置旗；2.0 与 2^-126 在五个 frm 下的返回位型
   与「按 frm 舍入 k·LN2_f32」逐条相符（30/30 pass），返工前归档在同一核对里
   10/30 fail（RDN 下 x = 1 为 -0、x = 2 低 1 ulp；RTZ/RUP 下 2^-126 低 1 ulp）。

   特殊路径对照
   ------------
   Upstream sends every lane of the unsigned test below to
   logf_specialcase once any lane trips it; the cells keep the same hot/cold
   split and handle the group in one pass.  逐项对照（迁移行号以 m1 为例；
   m2/m4/m8 的同名语句行号与之相同，仅向量类型不同）:

   | 输入                  | 上游                                  | 迁移                                            | 迁移结果与置旗                     |
   | x = +0/-0             | src/optimized/logf.c:153 (NINFBITPATT, ALM_E_DIV_BY_ZER0) | logf/amd_aocl-logf_m1.c:252 | 返回 0xff800000 (-inf)             |
   | x = +0/-0 置 DZ        | src/alm_special.c:48                            | logf/amd_aocl-logf_m1.c:259-260    | 仅置粘滞 DZ，无 NX/NV             |
   | x 为负有限或 -inf      | src/optimized/logf.c:165 (QNANBITPATT, ALM_E_IN_X_NEG) | logf/amd_aocl-logf_m1.c:249-250 | 返回 0x7fc00000                    |
   | x 为负有限或 -inf 置旗  | src/alm_special.c:52                            | logf/amd_aocl-logf_m1.c:261-263    | 仅置粘滞 NV                        |
   | x = qNaN               | src/optimized/logf.c:159                         | logf/amd_aocl-logf_m1.c:246-248    | 原样返回 x（保留 payload 与符号）  |
   | x = sNaN               | src/optimized/logf.c:161 (QNANBITPATT, ALM_E_IN_X_NAN) | logf/amd_aocl-logf_m1.c:241、:246 | 返回 0x7fc00000，置 NV         |
   | x = +inf               | src/optimized/logf.c:168                         | logf/amd_aocl-logf_m1.c:251        | 返回 0x7f800000，不置旗            |
   | x 为次正规            | src/optimized/logf.c:175-176                     | logf/amd_aocl-logf_m1.c:206-226    | 位型归一化后走同一多项式，置 NX    |
   | 分流条件              | src/optimized/vec/vrs4_logf.c:214                 | logf/amd_aocl-logf_m1.c:281-283    | (vx-0x00800000) 无符号 < 0x7f000000 走热路径，否则走冷路径 |
   | 普通正有限值          | src/optimized/vec/vrs4_logf.c:212                | logf/amd_aocl-logf_m1.c:130、:163、:289 | 上游原句 n*ln2+q 一个 FMA 即返回值；每个不精确结果置 NX |
   | x = 2^k 精确幂（含次正规精确幂） | src/optimized/vec/vrs4_logf.c:212      | logf/amd_aocl-logf_m1.c:132-162    | 掩码命中时做一次丢弃的 `1.0f+LN2_LO` 置 NX；返回值仍是融合，上游单常量在此不置旗 |
   | x = +1.0（热/冷路径） | src/optimized/logf.c:112 (return 0 if x = 1)     | logf/amd_aocl-logf_m1.c:176-181（钉定）、:290 与 :256-257（两条返回路径） | 上游标量用分支直接返回 0；单元无分支，改用位选择把原始 +1 位型钉成 +0x00000000：RDN 下融合给 -0，钉定后任意 frm 都是 +0，不置旗 |
   The subnormal lane is normalised by rebuilding exactly the bit pattern of
   the scalar `ux = asuint32(x * 0x1p23f); ux -= 23 << 23` step (the
   multiplication is exact, so the pattern is built with integer arithmetic
   instead of a floating-point multiply); the exponent field wraps for the
   smallest inputs, which is what the arithmetic shift of the reduction
   expects.

   置旗辅助登记
   ------------
   置旗与返回值严格分离：两个 noinline 标量 helper 各做一次除法、结果丢弃
   （result discarded），不写 CSR、不写 errno，调用点由掩码归约保护，仅在组内
   确有该类道路时才进入；第三处 NX 见证是内联的丢弃标量加法（不调用、不落
   返回值）。三处探针：
   * aocl_logf_raise_div_by_zero：1.0f/0.0f，置粘滞 DZ；结果丢弃
     （logf/amd_aocl-logf_m1.c:63 定义，:260 调用）。
   * aocl_logf_raise_invalid：0.0f/0.0f，置粘滞 NV；结果丢弃
     （logf/amd_aocl-logf_m1.c:72 定义，:263 调用）。
   * NX 见证：1.0f + LN2_LO，置粘滞 NX；结果经 `asm volatile` 丢弃
     （logf/amd_aocl-logf_m1.c:150-162，位于多项式例程内，热路径 :289 与
     冷路径 :235 都会经过；只对「尾数字段为 0 且 x ≠ 1」的组执行）。
   三处的操作数都不进入返回路径：入口返回的位型只由整数合并与多项式结果构成，
   四档全部如此。

   表项数与常量数
   --------------
   表项数=12（amd_aocl_logf_poly，上游 VRS4_LOGF_MAX_POLY_SIZE=12），
   常量数=12（同一张系数表，其中 0..10 被 POLY_EVAL_10 读取，11 号为上游
   预留槽）。除这 12 个表项外，单元只使用本头文件的标量位型/指数宏，
   没有其它常量表。 */

#ifndef AMD_AOCL_LOGF_H
#define AMD_AOCL_LOGF_H

/* Bit patterns of the reduction (constants of the source, named after the
   upstream macros of logf.c). */
#define AOCL_LOGF_OFF       0x3f2aaaabu  /* 2/3: rebase point of the reduction */
#define AOCL_LOGF_MANT      0x007fffffu  /* MANTBITS_SP32 */
#define AOCL_LOGF_MIN       0x00800000u  /* IMPBIT_SP32, smallest normal */
#define AOCL_LOGF_SPAN      0x7f000000u  /* PINFBITPATT_SP32 - IMPBIT_SP32 */
#define AOCL_LOGF_PINF      0x7f800000u  /* PINFBITPATT_SP32 */
#define AOCL_LOGF_ABS       0x7fffffffu  /* magnitude mask */
#define AOCL_LOGF_SIGN      0x80000000u  /* SIGNBIT_SP32 */
#define AOCL_LOGF_QNANBIT   0x00400000u  /* QNANBITPATT_SP32: quiet bit */
#define AOCL_LOGF_ONE       0x3f800000u  /* bits of 1.0f */
#define AOCL_LOGF_PINF_BITS 0x7f800000u  /* logf(+inf) */
#define AOCL_LOGF_NINF_BITS 0xff800000u  /* logf(+-0) */
#define AOCL_LOGF_QNAN_BITS 0x7fc00000u  /* logf(negative) and sNaN quieting */
#define AOCL_LOGF_EXPSHIFT  23
#define AOCL_LOGF_BIAS      127u
#define AOCL_LOGF_LN2       0x1.62e43p-1f /* ln 2 of the source, f32 */
/* ln 2 low part, derived (not a table entry): ln 2 - 0x1.62e43p-1f, rounded to
   f32.  Operand of the discarded NX witness only: the source's single fusion
   q = n*LN2 + q is exact for every input whose reduction is exact (r = +0,
   q = +0, so it computes just round(k*ln2_f32), exactly representable for
   every |k| <= 12 and part of the larger two-multiples), and such a lane would
   return k*ln2 with no flag at all, while _logf_required_flags requires NX for
   every positive finite input other than 1.  |LN2_LO| = 1.02*2^-29 < 2^-24,
   so 1.0f + LN2_LO is inexact in every rounding mode and raises NX and nothing
   else; the sum is discarded, so no returned bit depends on this constant and
   every lane returns the fusion untouched.  See 受控偏离 (2) and 置旗辅助登记
   below. */
#define AOCL_LOGF_LN2_LO    -0x1.05c61p-29f

/* Coefficients of POLY_EVAL_10, in the upstream order c0..c10 (index 0 = the
   constant term) plus the reserved slot 11; defined once in
   common/amd_aocl/amd_aocl-logf-tables.c. */
extern const float amd_aocl_logf_poly[12];

#endif /* AMD_AOCL_LOGF_H */
