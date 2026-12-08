/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2023-2025 Rivos Inc. */
/* Derived from veclibm include/rvvlm_logD.inc.h (F_VER2, RVVLM_LOGD_ATANH) */
/* Full license text: see ../LICENSES.md  (MIT) */

/* veclibm logf: the shared declarations of the four binary32 cells.

   来源与类型改写
   --------------
   Upstream veclibm publishes log/log2/log10 for binary64 only
   (include/rvvlm_logD.inc.h, F_VER2 == RVVLM_LOGD_ATANH, submodule
   3082474e5333d8cb37068afea8a6c9d3762b32dd, consumed from
   thirdparty/veclibm/include/rvvlm_logD.inc.h:180-282).  The frozen source
   is therefore source_type = f64 and the migration target is f32, so the
   algorithm is rewritten as a binary32 implementation, conversion =
   f64_to_f32, rewrite_files = all six deliverables.  No binary64 call is
   made at run time and no binary64 value is truncated after evaluation; the
   only binary64 data in this migration are the record literals quoted below.

   §3 类型分类：impl_kind = rebuild（只有 binary64 实现，按 SEW=32 位宽重写）。
   冻结的 s01-locate/veclibm/locate.tsv 与 s02-audit/veclibm/audit.tsv 仍把 impl_kind
   记作 vector，与本分类冲突；按审核意见该类型记录须由上游阶段更正，
   迁移阶段不改冻结表，upstream.tsv 继续逐字节沿用冻结值。

   Kept from upstream, operation for operation: the bit-twiddle range
   reduction (X in [0.707, 1.414)), the 2 atanh residual chain (vfdiv plus two
   Newton corrections plus vfrec7), the special-value substitution and the
   merge order, the 2^64 pre-scale of positive subnormals with n_adjust = 64,
   and the VLA-nomask Nx entry contract (whole register group, no mask
   operand, no observed vl).

   Changed by the conversion:
   - the polynomial is regrouped as a plain degree-6 Horner chain in
     s = r^2; upstream's r^6 split (rvvlm_logD.inc.h:223-236) is a binary64
     device (r^6 would underflow in binary32) and is algebraically the same
     series, the seven coefficients being the binary32 roundings of the
     upstream literals in their series order;
   - the two-sum reconstruction keeps the upstream PROD_X1Y1 / FAST2SUM
     structure (rvvlm.h:157, :115) with log(2) split as ln2_hi + ln2_lo in
     binary32 instead of binary64.

   精度预算
   --------
   X in [0.707, 1.414) gives |r| = |2(X-1)/(X+1)| <= 0.3429.
   (1) reduction: numer = 2(X-1) (exact by Sterbenz and an exact doubling),
       denom = X+1 (exact) and delta_d = (1-denom)+X (exact in both binades
       of X) leave one rounding in the vfdiv quotient, which the two Newton
       corrections absorb; vfrec7 contributes 2^-7 relative to delta_r, i.e.
       below 2^-32 relative to r;
   (2) polynomial: truncation after the s^6 term is r^15/245760 < 5e-13, and
       six fused Horner steps contribute at most 6*2^-24 relative to P(s),
       below 0.03 ULP of the result;
   (3) reconstruction: n*ln2_hi is split exactly by PROD_X1Y1, A+r by
       FAST2SUM (|A| >= |r| for every n, and n = 0 is exact), so one final
       rounding remains.
   Worst case over the binary32 domain, measured with the development
   differential simulation (39946550 samples: every exponent, all 2^23-1
   subnormals, the three binades around 1 exhaustively, the extreme
   exponents, FLT_MIN and FLT_MAX): max 0.5405 ULP, p99.999 = 0.5266,
   mean 0.2500, no value above 0.5405 -> strict <= 1.0 ULP tier.  The
   derivation and the measured distribution are recorded in
   data/run/s03-migrate/veclibm/raw/.
   OF/UF cannot be raised: |log| <= 103.28 < FLT_MAX, and even for
   |x-1| = 2^-23 the intermediate |r|^3 is around 2^-69, far above FLT_MIN.

   状态契约
   --------
   errno is never referenced, frm is never read and no CSR is written (the
   upstream SET_ROUNDTONEAREST / RESTORE_FRM pair at rvvlm_logD.inc.h:186 and
   :281 is deliberately not migrated, see the deviation notes).  The
   caller's rounding mode and the incoming sticky flags are therefore
   preserved bit for bit; the flags the binary32 contract requires (DZ for
   +-0, NV for negative / -inf / sNaN, NX for every positive finite x != 1)
   are raised by the arithmetic and never cleared.  x == 1.0 is flag-free and
   returns exactly +0 in every rounding mode: the cells select the +0 from the
   original input word at the end of the kernel, because under
   roundTowardNegative the exact zero sums of the numeric path would
   otherwise be signed -0 (IEEE 754-2019 6.3).

   The four cells are independent: each one recomputes SETVLMAX, neither
   calls nor is called by another cell, and they share only this header and
   the constant table, which is the arrangement allowed for pure constants
   and licensing material.

   常量表
   ------
   common/veclibm/veclibm-logf-tables.c carries the shared working set:
   表项数 = 0 lookup entries (F_VER2 needs no table; F_VER1's 128-entry
   table is not part of this migration) and 常量个数 = 7 polynomial
   coefficients, plus the ln2_hi/ln2_lo split of log(2).  All members are
   binary32 literals, const, and independent of frm.

   偏离说明
   --------
   * f64 -> f32 conversion as described above (required by the frozen task:
     the source has no binary32 implementation).
   * SET_ROUNDTONEAREST / RESTORE_FRM not migrated: cells never write frm,
     so the result is produced in the caller's rounding mode.  The upstream
     variant forces RNE; the evaluation here is RNE-derived, and the
     accuracy figures above are RNE figures.
   * The upstream F_VER1 (table) variant and the log2/log10 instantiations of
     the same file are out of scope; only F_VER2 natural log is migrated.
   * No errno (ERANGE) signalling, matching the vector ABI of this library.
   * The special return is built with bit-pattern merges over the numeric
     result instead of the upstream vy_special chain (rvvlm_logD.inc.h:17-25
     builds a substituted argument, :24-25 evaluates vfrec7 + vfadd on it and
     :273 merges it).  The merges are exact and raise nothing, so the two
     sticky flags the contract needs are produced by two discarded probes
     instead: 1/0 on the zero lanes (DZ) and 0/0 on the negative / NaN lanes
     (NV), both masked so every other lane is exact.  This keeps the f32
     pipeline free of a second special-value evaluation while leaving the
     observable value and flag effects identical; it was verified by the
     directed semantic rows of the accuracy gate (see 特殊路径对照 below).
   * A qNaN input is returned as the canonical 0x7fc00000 rather than with its
     own payload; the class, the sign of the result and the (absent) flags are
     unchanged.
   * +1.0 is not a special class on the upstream stencil, but its logarithm is
     the only exact zero in the domain; the cells force +0 for it by word
     comparison on the original input, so the sign is right for every frm (see
     the table below and 状态契约).

   特殊路径对照 (upstream rvvlm_logD.inc.h -> migration cell)
   ---------------------------------------------------------
   * +-0 -> -inf 且置 DZ: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:19 (+0 先替换为 -0), :24 vfrec7(-0) = -inf 触发 DZ; 迁移 logf/veclibm-logf_m1.c 位型合并 0xff800000 于 :159，DZ 由 :180 的 flag_dz 探针产生（零值 lane 上屏蔽 1/0，结果丢弃）
   * 负域 / -inf -> 规范 qNaN 且置 NV: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:17 (负参数替换为 sNaN), :24-25 vfrec7(sNaN) 得 qNaN 并置 NV; 迁移 logf/veclibm-logf_m1.c 位型合并 0x7fc00000 于 :160，NV 由 :181 的 flag_nv 探针产生（负域 lane 上屏蔽 0/0，结果丢弃）
   * sNaN -> 规范 qNaN 且置 NV: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:10 (0x3BF 含 sNaN 类), :24-25 vfrec7(sNaN) 置 NV 得 qNaN; 迁移 logf/veclibm-logf_m1.c 位型合并 0x7fc00000 于 :160，NV 由 :181 的 flag_nv 探针产生（0/0，结果丢弃）
   * qNaN -> 规范 qNaN 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:10 (0x3BF 含 qNaN 类), :24-25 静止 NaN 静默传导; 迁移 logf/veclibm-logf_m1.c 位型合并 0x7fc00000 于 :160，不产生任何标志
   * +inf -> +inf 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:24-25 vfrec7(+inf) = +0, +inf + 0 = +inf; 迁移 logf/veclibm-logf_m1.c 位型合并 0x7f800000 于 :161，不产生任何标志
   * 正次正规 -> 乘 2^64 且 n_adjust = 64: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:22 (把 1.0 替换集收窄到 0x39F, 正次正规不在其中), :29 (n_adjust = 64), :30 (vx * 0x1.0p64); 迁移 logf/veclibm-logf_m1.c :97 的 0x39F 合并保留次正规原值, :98 屏蔽式 vfmul_vf, :109 n_adjust = 64
   * 正有限 x != 1 -> NX: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:212-219 (DIV_N1D2 的商不精确), :271 (末次 vfadd); 迁移 logf/veclibm-logf_m1.c :122 vfdiv_vv, :153 末次 vfadd
   * +1.0 -> +0 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:186 (SET_ROUNDTONEAREST 包住 kernel), :212-271 的零和因此在 RNE 下恒为 +0; 迁移 logf/veclibm-logf_m1.c:173 按原输入字位合并 0x00000000（:172 的 vmseq 0x3f800000），所有 frm 下返回 +0，不产生任何标志
   * +-0 -> -inf 且置 DZ: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:19 (+0 先替换为 -0), :24 vfrec7(-0) = -inf 触发 DZ; 迁移 logf/veclibm-logf_m2.c 位型合并 0xff800000 于 :159，DZ 由 :180 的 flag_dz 探针产生（零值 lane 上屏蔽 1/0，结果丢弃）
   * 负域 / -inf -> 规范 qNaN 且置 NV: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:17 (负参数替换为 sNaN), :24-25 vfrec7(sNaN) 得 qNaN 并置 NV; 迁移 logf/veclibm-logf_m2.c 位型合并 0x7fc00000 于 :160，NV 由 :181 的 flag_nv 探针产生（负域 lane 上屏蔽 0/0，结果丢弃）
   * sNaN -> 规范 qNaN 且置 NV: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:10 (0x3BF 含 sNaN 类), :24-25 vfrec7(sNaN) 置 NV 得 qNaN; 迁移 logf/veclibm-logf_m2.c 位型合并 0x7fc00000 于 :160，NV 由 :181 的 flag_nv 探针产生（0/0，结果丢弃）
   * qNaN -> 规范 qNaN 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:10 (0x3BF 含 qNaN 类), :24-25 静止 NaN 静默传导; 迁移 logf/veclibm-logf_m2.c 位型合并 0x7fc00000 于 :160，不产生任何标志
   * +inf -> +inf 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:24-25 vfrec7(+inf) = +0, +inf + 0 = +inf; 迁移 logf/veclibm-logf_m2.c 位型合并 0x7f800000 于 :161，不产生任何标志
   * 正次正规 -> 乘 2^64 且 n_adjust = 64: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:22 (把 1.0 替换集收窄到 0x39F, 正次正规不在其中), :29 (n_adjust = 64), :30 (vx * 0x1.0p64); 迁移 logf/veclibm-logf_m2.c :97 的 0x39F 合并保留次正规原值, :98 屏蔽式 vfmul_vf, :109 n_adjust = 64
   * 正有限 x != 1 -> NX: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:212-219 (DIV_N1D2 的商不精确), :271 (末次 vfadd); 迁移 logf/veclibm-logf_m2.c :122 vfdiv_vv, :153 末次 vfadd
   * +1.0 -> +0 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:186 (SET_ROUNDTONEAREST 包住 kernel), :212-271 的零和因此在 RNE 下恒为 +0; 迁移 logf/veclibm-logf_m2.c:173 按原输入字位合并 0x00000000（:172 的 vmseq 0x3f800000），所有 frm 下返回 +0，不产生任何标志
   * +-0 -> -inf 且置 DZ: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:19 (+0 先替换为 -0), :24 vfrec7(-0) = -inf 触发 DZ; 迁移 logf/veclibm-logf_m4.c 位型合并 0xff800000 于 :159，DZ 由 :180 的 flag_dz 探针产生（零值 lane 上屏蔽 1/0，结果丢弃）
   * 负域 / -inf -> 规范 qNaN 且置 NV: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:17 (负参数替换为 sNaN), :24-25 vfrec7(sNaN) 得 qNaN 并置 NV; 迁移 logf/veclibm-logf_m4.c 位型合并 0x7fc00000 于 :160，NV 由 :181 的 flag_nv 探针产生（负域 lane 上屏蔽 0/0，结果丢弃）
   * sNaN -> 规范 qNaN 且置 NV: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:10 (0x3BF 含 sNaN 类), :24-25 vfrec7(sNaN) 置 NV 得 qNaN; 迁移 logf/veclibm-logf_m4.c 位型合并 0x7fc00000 于 :160，NV 由 :181 的 flag_nv 探针产生（0/0，结果丢弃）
   * qNaN -> 规范 qNaN 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:10 (0x3BF 含 qNaN 类), :24-25 静止 NaN 静默传导; 迁移 logf/veclibm-logf_m4.c 位型合并 0x7fc00000 于 :160，不产生任何标志
   * +inf -> +inf 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:24-25 vfrec7(+inf) = +0, +inf + 0 = +inf; 迁移 logf/veclibm-logf_m4.c 位型合并 0x7f800000 于 :161，不产生任何标志
   * 正次正规 -> 乘 2^64 且 n_adjust = 64: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:22 (把 1.0 替换集收窄到 0x39F, 正次正规不在其中), :29 (n_adjust = 64), :30 (vx * 0x1.0p64); 迁移 logf/veclibm-logf_m4.c :97 的 0x39F 合并保留次正规原值, :98 屏蔽式 vfmul_vf, :109 n_adjust = 64
   * 正有限 x != 1 -> NX: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:212-219 (DIV_N1D2 的商不精确), :271 (末次 vfadd); 迁移 logf/veclibm-logf_m4.c :122 vfdiv_vv, :153 末次 vfadd
   * +1.0 -> +0 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:186 (SET_ROUNDTONEAREST 包住 kernel), :212-271 的零和因此在 RNE 下恒为 +0; 迁移 logf/veclibm-logf_m4.c:173 按原输入字位合并 0x00000000（:172 的 vmseq 0x3f800000），所有 frm 下返回 +0，不产生任何标志
   * +-0 -> -inf 且置 DZ: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:19 (+0 先替换为 -0), :24 vfrec7(-0) = -inf 触发 DZ; 迁移 logf/veclibm-logf_m8.c 位型合并 0xff800000 于 :159，DZ 由 :180 的 flag_dz 探针产生（零值 lane 上屏蔽 1/0，结果丢弃）
   * 负域 / -inf -> 规范 qNaN 且置 NV: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:17 (负参数替换为 sNaN), :24-25 vfrec7(sNaN) 得 qNaN 并置 NV; 迁移 logf/veclibm-logf_m8.c 位型合并 0x7fc00000 于 :160，NV 由 :181 的 flag_nv 探针产生（负域 lane 上屏蔽 0/0，结果丢弃）
   * sNaN -> 规范 qNaN 且置 NV: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:10 (0x3BF 含 sNaN 类), :24-25 vfrec7(sNaN) 置 NV 得 qNaN; 迁移 logf/veclibm-logf_m8.c 位型合并 0x7fc00000 于 :160，NV 由 :181 的 flag_nv 探针产生（0/0，结果丢弃）
   * qNaN -> 规范 qNaN 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:10 (0x3BF 含 qNaN 类), :24-25 静止 NaN 静默传导; 迁移 logf/veclibm-logf_m8.c 位型合并 0x7fc00000 于 :160，不产生任何标志
   * +inf -> +inf 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:24-25 vfrec7(+inf) = +0, +inf + 0 = +inf; 迁移 logf/veclibm-logf_m8.c 位型合并 0x7f800000 于 :161，不产生任何标志
   * 正次正规 -> 乘 2^64 且 n_adjust = 64: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:22 (把 1.0 替换集收窄到 0x39F, 正次正规不在其中), :29 (n_adjust = 64), :30 (vx * 0x1.0p64); 迁移 logf/veclibm-logf_m8.c :97 的 0x39F 合并保留次正规原值, :98 屏蔽式 vfmul_vf, :109 n_adjust = 64
   * 正有限 x != 1 -> NX: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:212-219 (DIV_N1D2 的商不精确), :271 (末次 vfadd); 迁移 logf/veclibm-logf_m8.c :122 vfdiv_vv, :153 末次 vfadd
   * +1.0 -> +0 且不置标志: 上游 thirdparty/veclibm/include/rvvlm_logD.inc.h:186 (SET_ROUNDTONEAREST 包住 kernel), :212-271 的零和因此在 RNE 下恒为 +0; 迁移 logf/veclibm-logf_m8.c:173 按原输入字位合并 0x00000000（:172 的 vmseq 0x3f800000），所有 frm 下返回 +0，不产生任何标志
   */

#ifndef VECLIBM_LOGF_H
#define VECLIBM_LOGF_H

/* The binary32 constants of the 2 atanh series.  The upstream binary64
   literals (rvvlm_logD.inc.h:226-236, poly_left then poly_right) are quoted
   so the derivation of every binary32 value stays auditable; each pair maps
   to one array slot, in the upstream series order:
     poly[0] = 1/12    = 0x1.5555555555594p-4
     poly[1] = 1/80    = 0x1.999999997f6b6p-7
     poly[2] = 1/448   = 0x1.2492494248a48p-9
     poly[3]           = 0x1.c71c51c73bb7fp-12
     poly[4]           = 0x1.74664bed42062p-14
     poly[5]           = 0x1.39a071f83b771p-16
     poly[6]           = 0x1.2f123764244dfp-18
   and log(2) = ln2_hi + ln2_lo with ln2_hi the binary32 rounding of log(2).  */
struct veclibm_logf_data {
  float ln2_hi, ln2_lo;
  float poly[7];
};

extern const struct veclibm_logf_data veclibm_logf_data;

#endif /* VECLIBM_LOGF_H */
