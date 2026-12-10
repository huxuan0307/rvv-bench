# 许可证与来源

本目录是独立 benchmark 实验快照，不修改已安装库。除下文各来源分节标注的例外，数学实现与表数据依据 LGPL-2.1-or-later 发布；完整许可见 [COPYING.LIB](<COPYING.LIB>)。各源文件保留原上游版权注释。

## cosf f32 九源许可概览

cosf 迁移涉及九个上游来源，各自按上游许可分发，与 COPYING.LIB 的 LGPL-2.1-or-later 并存。交付代码在文件头 4 行统一给出 SPDX 标识、版权、上游出处与许可正文位置；本文件按来源分节给出出处、交付文件清单与许可全文或指向。

| 来源 | 许可 | 正文位置 |
| --- | --- | --- |
| glibc | LGPL-2.1-or-later | [COPYING.LIB](<COPYING.LIB>) |
| x86_svml | LGPL-2.1-or-later | [COPYING.LIB](<COPYING.LIB>) |
| arm_advsimd | LGPL-2.1-or-later | [COPYING.LIB](<COPYING.LIB>) |
| arm_sve | LGPL-2.1-or-later | [COPYING.LIB](<COPYING.LIB>) |
| sleef_3.5ulp | BSL-1.0 | [COPYING.BSL-1.0](<COPYING.BSL-1.0>) 与下文全文 |
| amd_aocl | BSD-3-Clause | 下文全文 |
| highway | Apache-2.0 AND BSD-3-Clause | 下文全文 |
| core-math | MIT | 下文全文 |
| rlibm | MIT | 下文全文 |

非 cosf 来源（double log/exp/pow、binary32 logf/expf、double sin/cos）的许可与出处见下一节。

## 非 cosf 来源（基线）

- double log：GNU libc dbl-64 e_log.c、e_log_data.c，Copyright (C) 2018–2026 Free Software Foundation, Inc.；冻结来源为2251任务batch05。
- double exp、pow：GNU libc dbl-64 e_exp.c、e_exp_data.c、e_pow.c、e_pow_log_data.c，Copyright (C) 2018–2026 Free Software Foundation, Inc.；冻结来源分别为batch03、batch04。
- binary32 logf、expf：GNU libc flt-32 e_logf.c、e_logf_data.c、e_expf.c、e_exp2f_data.c，Copyright (C) 2017–2026 Free Software Foundation, Inc.；冻结来源为batch03。
- double sin、cos：GNU libc IBM Accurate Mathematical Library s_sin.c、usncs.h、sincostab.c，Copyright (C) 2001–2026 Free Software Foundation, Inc.；冻结来源为batch04。

本轮改编把原array内部每chunk算法提取为共享内联寄存器核，新增unmasked Nx向量PCS入口；表数据、分类、FMA、范围约简与数学表达式保留。cold分支返回局部结果，数组壳stripmine，Nx壳设VLMAX。当前归档边界与复现方法见 [README.md](<README.md>)；历史来源身份文件不在此源码树中，不作为隐式依赖。构建时对本次源码、许可证及工具重新记录 SHA。

## cosf 各来源许可与来源说明

## cosf 代码卫生清理（glibc 来源，2026-11-27）

本轮把 binary32 `cosf` 的四格（LMUL1/2/4/8）按「短 license 头 + 无 deadcode + 无宏控制 + 常量表独立编译单元」重写。六个交付文件的**前 4 行**是固定短头（SPDX 标识、版权、上游出处、许可证全文位置），许可证正文**不进代码文件**：LGPL-2.1-or-later 全文见本目录同级 [COPYING.LIB](<COPYING.LIB>)（501 行，ASCII，未改动），一般性说明见本文第一节。

| 交付文件 | SPDX | 上游出处 |
| --- | --- | --- |
| [header/glibc.h](<header/glibc.h>) | LGPL-2.1-or-later | GNU libc `sysdeps/ieee754/flt-32/s_cosf.c`（含 `s_sincosf.h`、`sincosf_poly.h` 的算法与 `sinf_poly()` 多项式选择），TOINT_INTRINSICS == 0 分支 |
| [cosf/glibc-cosf_m1.c](<cosf/glibc-cosf_m1.c>) | LGPL-2.1-or-later | 同上（RVV LMUL1 格：`_ZGV1Nxv_cosf`、`cosfvec_m1`、`_ZGV1N4v_cosf`） |
| [cosf/glibc-cosf_m2.c](<cosf/glibc-cosf_m2.c>) | LGPL-2.1-or-later | 同上（RVV LMUL2 格：`_ZGV2Nxv_cosf`、`cosfvec_m2`、`_ZGV2N8v_cosf`） |
| [cosf/glibc-cosf_m4.c](<cosf/glibc-cosf_m4.c>) | LGPL-2.1-or-later | 同上（RVV LMUL4 格：`_ZGV4Nxv_cosf`，f64 LMUL8 工作类型） |
| [cosf/glibc-cosf_m8.c](<cosf/glibc-cosf_m8.c>) | LGPL-2.1-or-later | 同上（RVV LMUL8 格：`_ZGV8Nxv_cosf`，由两个 f32 LMUL4 半组拼装） |
| [common/glibc/glibc-cosf-tables.c](<common/glibc/glibc-cosf-tables.c>) | LGPL-2.1-or-later | GNU libc `sysdeps/ieee754/flt-32/s_sincosf_data.c` 的 `__sincosf_table[0]`（`sincosf_poly.h` 的 `sincos_t`），只保留 cosf 实际读取的 `hpi_inv`、`hpi`、`c0`–`c4`、`s1`–`s3` |

版权人：Free Software Foundation, Inc.，与上游 flt-32 源文件一致（`Copyright (C) 2018-2026 Free Software Foundation, Inc.`）。四个格文件与 header 的相对路径深度是 `../`，`common/glibc/` 是 `../../`。`kernels/common/sincosfvec_data.c` 仍保留给其它函数使用，cosf 已不再依赖它（归档里不再有该 support 对象）。

## x86_svml cosf 交付文件清单（2026-11-27 cosf 代码卫生清理轮）

x86_svml（GNU libc 树内 SVML 汇编内核）→ **LGPL-2.1-or-later**，许可证全文见 [COPYING.LIB](<COPYING.LIB>)（501 行，本目录内未改动；本备注不复述全文）。

上游出处：GNU libc `sysdeps/x86_64/fpu/multiarch/svml_s_cosf4_core_sse4.S`、`svml_s_cosf8_core_avx2.S`、`svml_s_cosf16_core_avx512.S`（汇编内核，取 FMA 路径）与 `sysdeps/x86_64/fpu/svml_s_trig_data.S`（常量表），Copyright (C) 2014-2026 Free Software Foundation, Inc.；ifunc 分派器 `svml_s_cosf{4,8,16}_core.c` 为 x86 专有选择逻辑，未迁移。本来源与 Intel oneAPI SVML 的 Apache-2.0 无关。

每个交付 `.c`/`.h` 的前 4 行固定为 SPDX、版权、上游出处、全文位置（`header/`、`cosf/` 用 `../`，`common/x86_svml/` 用 `../../`）。逐条清单：

| 文件 | SPDX | 上游出处 |
| --- | --- | --- |
| `header/x86_svml.h` | LGPL-2.1-or-later | 三个汇编内核 + `svml_s_trig_data.S`；本源 cosf 四格的出处说明与 2/Pi 常量表 `extern` 声明 |
| `common/x86_svml/x86_svml-cosf-tables.c` | LGPL-2.1-or-later | `svml_s_trig_data.S`（`__svml_s_trig_data` 的 2/Pi 224 位定点表，符号 `x86_svml_cosf_two_over_pi_bits`） |
| `cosf/x86_svml-cosf_m1.c` | LGPL-2.1-or-later | 上述三内核的 FMA 路径 + 自含 Payne-Hanek 冷路（LMUL1 VLA-nomask 入口 `_ZGV1Nxv_cosf`） |
| `cosf/x86_svml-cosf_m2.c` | LGPL-2.1-or-later | 同上（LMUL2 VLA-nomask 入口 `_ZGV2Nxv_cosf`） |
| `cosf/x86_svml-cosf_m4.c` | LGPL-2.1-or-later | 同上（LMUL4 VLA-nomask 入口 `_ZGV4Nxv_cosf`；热体拆为叶子函数） |
| `cosf/x86_svml-cosf_m8.c` | LGPL-2.1-or-later | 同上（LMUL8 VLA-nomask 入口 `_ZGV8Nxv_cosf`；热体拆为叶子函数） |

## arm_advsimd / cosf 交付文件清单

上游出处（本小节 6 个文件共用）：GNU libc `sysdeps/aarch64/fpu/advsimd/cosf.c`（快速域）与 `sysdeps/aarch64/fpu/advsimd/v_trigf_fallback.h`（特殊域，含 4/pi 约简、八分圆表与 double-float sin/cos 求值），Copyright (C) 2023–2026 Free Software Foundation, Inc.，冻结 revision `083fdd7664c8b5ffba0e24d3e099ab26f8611829`。许可为 LGPL-2.1-or-later，完整文本见 [COPYING.LIB](<COPYING.LIB>)（501 行，未改动）。

| 交付文件 | SPDX | 上游出处 |
|---|---|---|
| `cosf/arm_advsimd-cosf_m1.c` | LGPL-2.1-or-later | 同上 cosf.c + v_trigf_fallback.h；LMUL1 例化，单函数入口 + Estrin 多项式 |
| `cosf/arm_advsimd-cosf_m2.c` | LGPL-2.1-or-later | 同上 cosf.c + v_trigf_fallback.h；LMUL2 例化，单函数入口 + Estrin 多项式 |
| `cosf/arm_advsimd-cosf_m4.c` | LGPL-2.1-or-later | 同上 cosf.c + v_trigf_fallback.h；LMUL4 例化，单函数入口 + Estrin 多项式 |
| `cosf/arm_advsimd-cosf_m8.c` | LGPL-2.1-or-later | 同上 cosf.c + v_trigf_fallback.h；LMUL8 例化，分流入口 + Horner 多项式 |
| `header/arm_advsimd.h` | LGPL-2.1-or-later | 同上两文件的出处、算法与移植说明，外加两张常量表的 extern 声明 |
| `common/arm_advsimd/arm_advsimd-cosf-tables.c` | LGPL-2.1-or-later | cosf.c 的 `FOUR_OVER_PI` 与 v_trigf_fallback.h 的 `SINCOS_K_PI_OVER_4` 常量数据；符号 `arm_advsimd_cosf_four_over_pi[64]`、`arm_advsimd_cosf_sincos_k_pi_over_4[16]` |

上述文件的前 4 行为统一短头：SPDX 标识、版权行、上游出处行、以及"完整许可见 `../LICENSES.md`（LGPL-2.1-or-later 全文见 `../COPYING.LIB`）"；`common/arm_advsimd/` 下相对路径深度为 `../../`。代码文件内不再重复粘贴许可全文。

## arm_sve（cosf 四格 VLA nomask）

许可：**LGPL-2.1-or-later**。每个交付文件首行写 SPDX 标识，第 4 行指向本文件与完整许可文本 [COPYING.LIB](<COPYING.LIB>)（本目录内 501 行原文，不逐文件复制全文）。

上游出处：GNU libc `sysdeps/aarch64/fpu/sve/cosf.c`、`sysdeps/aarch64/fpu/sve/sv_trigf_fallback.h`，Copyright (C) 2023–2026 Free Software Foundation, Inc.；冻结来源为上游提交 `083fdd7664c8b5ffba0e24d3e099ab26f8611829`。改编内容：SVE 三角函数指令（`FTSSEL`/`FTSMUL`/`FTMAD`）映射为本机 RVV 的掩码选择、符号位异或与融合乘加，四格按旧交付冻结配置分别取「符号异或 + Estrin」「掩码注入 + Estrin」「符号异或 + Horner」「掩码注入 + Horner」四种形式；与上游 SVE 的其余偏差（qNaN 比较置 NV、超域输入的全量求值等）记在 `header/arm_sve.h` 的 Remaining deviations 一段。

交付文件（6 个，均为 LGPL-2.1-or-later）：

- `cosf/arm_sve-cosf_m1.c`：LMUL1 格，unmasked Nx 入口 `_ZGV1Nxv_cosf`，符号异或 + Estrin 多项式。
- `cosf/arm_sve-cosf_m2.c`：LMUL2 格，unmasked Nx 入口 `_ZGV2Nxv_cosf`，掩码注入（`vfneg` 掩码版）+ Estrin 多项式。
- `cosf/arm_sve-cosf_m4.c`：LMUL4 格，unmasked Nx 入口 `_ZGV4Nxv_cosf`，符号异或 + Horner 多项式。
- `cosf/arm_sve-cosf_m8.c`：LMUL8 格，unmasked Nx 入口 `_ZGV8Nxv_cosf`，掩码注入 + Horner 多项式。
- `header/arm_sve.h`：四格共用的算法说明与常量表 `extern` 声明，不含实现。
- `common/arm_sve/arm_sve-cosf-tables.c`：纯常量表单一定义（`arm_sve_cosf_tab_d0` … `arm_sve_cosf_tab_d3`，各 16 个 float），构建时编成归档最前的 support 对象，四格共用同一份只读表。

以上改编与表数据的著作权归 Free Software Foundation；本目录内的四格入口、说明与常量表整理按同一许可（LGPL-2.1-or-later）发布。

## SLEEF 来源（BSL-1.0，与本目录 LGPL 部分彼此独立）

SLEEF 候选 `sleef_3.5ulp` **不继承本目录上文的 LGPL-2.1-or-later**，只按 Boost Software License 1.0（下称 BSL-1.0）发布。它与上文 glibc/IBM 来源的实现分属不同翻译单元、公开符号不同（`_ZGV{L}Nxv_cosf`），没有代码级衍合，因此不构成 LGPL 与 BSL-1.0 的混合授权。

本来源共 6 个交付文件，逐条列出路径、许可标识与上游出处。每个文件的前 4 行是短头：
`SPDX-License-Identifier` 声明、版权行、上游出处行、以及全文指引行（`header/` 与 `cosf/` 下指向 `../LICENSES.md`，`common/sleef_3.5ulp/` 下指向 `../../LICENSES.md`，即本文件）。许可证全文只放在本小节，代码文件内不再贴全文。

| 路径 | 许可标识 | 上游出处（SLEEF commit `7623d6cfa2712462880fa63a4d0f0b5f775d1a83`） |
| --- | --- | --- |
| `header/sleef_3.5ulp.h` | `SPDX-License-Identifier: BSL-1.0` | `src/libm/sleefsimdsp.c`（xcosf 与 reducef 系列）、`src/common/misc.h`、`src/common/df.h`、`src/arch/helperrvv.h`、`src/libm/rempitab.c`：出处/算法说明与常量表声明 |
| `common/sleef_3.5ulp/sleef_3.5ulp-cosf-tables.c` | `SPDX-License-Identifier: BSL-1.0` | `src/libm/rempitab.c` 的 `Sleef_rempitabsp[416]`，逐字节复制（纯常量数据，无代码） |
| `cosf/sleef_3.5ulp-cosf_m1.c` | `SPDX-License-Identifier: BSL-1.0` | `src/libm/sleefsimdsp.c` 的 `xcosf` 及其用到的 `vilogb2k_vi2_vf`、`vldexp3_vf_vf_vi2`、`rempisubf`、`rempif`；df 代数取 `src/common/df.h` 的 `ENABLE_FMA_SP` 分支；RVV 宏层 `src/arch/helperrvv.h`；常数取 `src/common/misc.h` |
| `cosf/sleef_3.5ulp-cosf_m2.c` | `SPDX-License-Identifier: BSL-1.0` | 同上 |
| `cosf/sleef_3.5ulp-cosf_m4.c` | `SPDX-License-Identifier: BSL-1.0` | 同上 |
| `cosf/sleef_3.5ulp-cosf_m8.c` | `SPDX-License-Identifier: BSL-1.0` | 同上 |

补充说明：

- 冻结来源：SLEEF 上游 commit `7623d6cfa2712462880fa63a4d0f0b5f775d1a83`（`7623d6c Update docs`）。
- 版权：Copyright Naoki Shibata and contributors 2010 - 2025。
- 与上游的差别：算法层只改表示，上游把多字值打包进更宽 LMUL（`vfloat2` = 2×LMUL），本目录改为两个同 LMUL 寄存器承载 (hi, lo)；公式、常数、约简层级与运算次序未改。工程层把常量表从每个格各自的 `static const` 副本改成 `common/sleef_3.5ulp/` 下一份外部常量对象（符号 `sleef_35ulp_cosf_rempitabsp`；来源名里的 `.` 不是合法 C 标识符字符，故写作 `_`），四格共用一份。
- BSL-1.0 要求「源码分发时保留版权声明与许可声明」，本目录的做法是：代码文件保留短头（SPDX + 版权 + 出处 + 全文指引），全文集中放在本小节；树内另有一份独立的 [COPYING.BSL-1.0](<COPYING.BSL-1.0>)，内容与本小节全文逐字相同，便于单独取用。

### Boost Software License 1.0 全文

```
Boost Software License - Version 1.0 - August 17th, 2003

Permission is hereby granted, free of charge, to any person or organization
obtaining a copy of the software and accompanying documentation covered by
this license (the "Software") to use, reproduce, display, distribute,
execute, and transmit the Software, and to prepare derivative works of the
Software, and to permit third-parties to whom the Software is furnished to
do so, all subject to the following:

The copyright notices in the Software and this entire statement, including
the above license grant, this restriction and the following disclaimer,
must be included in all copies of the Software, in whole or in part, and
all derivative works of the Software, unless such copies or derivative
works are solely in the form of machine-executable object code generated by
a source language processor.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE, TITLE AND NON-INFRINGEMENT. IN NO EVENT
SHALL THE COPYRIGHT HOLDERS OR ANYONE DISTRIBUTING THE SOFTWARE BE LIABLE
FOR ANY DAMAGES OR OTHER LIABILITY, WHETHER IN CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
DEALINGS IN THE SOFTWARE.
```

## AMD AOCL (BSD-3-Clause)

以下文件由 AMD AOCL（aocl-libm-ose）的算法迁移而来，全部标记 `SPDX-License-Identifier: BSD-3-Clause`，**不适用 COPYING.LIB 的 LGPL-2.1-or-later**：

| 文件 | SPDX 标识 | 算法出处（aocl-libm-ose） |
|---|---|---|
| `header/amd_aocl.h` | BSD-3-Clause | `src/optimized/vec/vrs4_cosf.c`、`src/optimized/vec/vrs8_cosf.c`（4/8 lane 的 f32 快路，两者算法与常量相同）、`src/optimized/cosf.c`（标量 optimized cosf：Cody-Waite / Payne-Hanek 归约 + minimax sin/cos）、`src/optimized/remainder_piby2_f.h`（Payne-Hanek 约化）、`src/alm_special.c`（`_sinf_cosf_special` 的 Inf/NaN 取值语义）；未采用 `src/optimized/vec/avx512/vrs16_cosf.c`（其标注 MAX ULP=4）。只保留 license 短头、出处/算法说明与常量表 `extern` 声明 |
| `common/amd_aocl/amd_aocl-cosf-tables.c` | BSD-3-Clause | `src/optimized/remainder_piby2_f.h`：Payne-Hanek 2/π 字节流 `two_by_pi_tail_P2F[40]` 与 π/2 缩放表 `sph_P2F[8]`、`slp_P2F[8]`。纯常量数据单元，符号加 `amd_aocl_cosf_` 前缀（`amd_aocl_cosf_two_by_pi_tail_P2F`、`amd_aocl_cosf_sph_P2F`、`amd_aocl_cosf_slp_P2F`），作为 support 对象排在归档最前 |
| `cosf/amd_aocl-cosf_m1.c` | BSD-3-Clause | 同上 vrs4/vrs8 快路 + `src/optimized/cosf.c` cold 车道标量端口；仅做 RVV ABI 适配（`riscv_vector_cc`、`vsetvlmax`），不含独立算法 |
| `cosf/amd_aocl-cosf_m2.c` | BSD-3-Clause | 同 `_m1.c` |
| `cosf/amd_aocl-cosf_m4.c` | BSD-3-Clause | 同 `_m1.c`（hot/cold 入口拆分已固化为无条件代码，原 `AOCL_COSF_LEAF_HOT` 选择开关已删除） |
| `cosf/amd_aocl-cosf_m8.c` | BSD-3-Clause | 同 `_m4.c` |

冻结来源与身份：仓库 `amd/aocl-libm-ose`，commit `155b5ab00879dd0d4fcf89aa602415ced5546218`，迁移过程中未修改上游源码。常量、多项式系数、归约阈值（`COSF_ARG_MAX = 5000000`）、分支顺序与源文件一致，改写点见 `header/amd_aocl.h` 文件头的「Fixed-width -> VLA mapping」与各格文件头；6 个交付文件（1 个 header、1 个 common 常量表单元、4 个格文件）的前 4 行统一为 `SPDX-License-Identifier` / `Copyright` / `Derived from` / `Full license text: see <相对路径>LICENSES.md` 短头，许可证全文只在本节。

AMD 上游版权与许可全文（BSD-3-Clause）：

```text
Copyright (C) 2008-2026 Advanced Micro Devices, Inc. All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:
1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its contributors
   may be used to endorse or promote products derived from this software without
   specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT,
INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA,
OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

## highway 来源（binary32 cosine）

- 上游：google/highway，冻结 commit `c7e9bed0ac0506357007d52d2eae0f3880ab19d6`，文件 `hwy/contrib/math/math-inl.h`（`CosSinImpl<float>::ToInt32/Poly/CosReduce/CosSignFromQuadrant`、`Cos<float>`），Copyright 2020 Google LLC；该文件同时带 `SPDX-License-Identifier: Apache-2.0` 与 `SPDX-License-Identifier: BSD-3-Clause`，本目录按这两个许可证的条款使用（不是 LGPL-2.1-or-later，不适用 COPYING.LIB）。该冻结 commit 的仓库根目录没有 NOTICE 文件，因此不触发 Apache-2.0 §4(d) 的 NOTICE 转发义务。
- 本来源交付文件（6 个；「路径 / SPDX / 上游出处」逐条列出，许可证正文见本节末）：
  - `header/highway.h` — SPDX: `Apache-2.0 AND BSD-3-Clause` — 上游 `hwy/contrib/math/math-inl.h`（`2/pi` 定长表为本目录自写，见 `common/highway/highway-cosf-tables.c`）。
  - `cosf/highway-cosf_m1.c` — SPDX: `Apache-2.0 AND BSD-3-Clause` — 上游 `hwy/contrib/math/math-inl.h`（LMUL1 格，`_ZGV1Nxv_cosf`）。
  - `cosf/highway-cosf_m2.c` — SPDX: `Apache-2.0 AND BSD-3-Clause` — 上游 `hwy/contrib/math/math-inl.h`（LMUL2 格，`_ZGV2Nxv_cosf`）。
  - `cosf/highway-cosf_m4.c` — SPDX: `Apache-2.0 AND BSD-3-Clause` — 上游 `hwy/contrib/math/math-inl.h`（LMUL4 格，`_ZGV4Nxv_cosf`）。
  - `cosf/highway-cosf_m8.c` — SPDX: `Apache-2.0 AND BSD-3-Clause` — 上游 `hwy/contrib/math/math-inl.h`（LMUL8 格，`_ZGV8Nxv_cosf`）。
  - `common/highway/highway-cosf-tables.c` — SPDX: `Apache-2.0 AND BSD-3-Clause` — 本目录自写纯数据（`floor(2/pi * 2^320)` 的 5 limb 表，符号 `highway_cosf_two_over_pi`）。
- 迁移范围：常量、范围约简、多项式与象限符号按上游取值与运算顺序保留（常量以精确 hex 字面量书写，与上游十进制字面量逐位相同）；新增的部分是本目录自写、同样按 Apache-2.0/BSD-3-Clause 提供的：(1) `|x| >= 39000` 的 Payne–Hanek 全域缩程与 `2/pi` 320 bit 定长表；(2) ±0、subnormal、Inf、NaN 的语义（上游未定义）；(3) 全域/特殊值 lane 走整寄存器标量分发的入口策略与 RNE frm 约定。
- musl `log.c` 归属：本来源的 Log 归约来自 Highway 对 musl `src/math/log.c` 的移植（上游 `hwy/contrib/math/math-inl.h:1241` 注记），musl 部分版权为 Copyright (C) 2005-2020 Rich Felker, et al.，按 MIT 许可使用。交付头 `header/highway-logf.h` 已逐字保留该版权与 MIT 许可声明；本节登记同一归属与全文，供本目录整体许可审查：

```text
musl src/math/log.c, Copyright (C) 2005-2020 Rich Felker, et al.
MIT License (https://spdx.org/licenses/MIT)

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the
"Software"), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be included
in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```


### Apache License 2.0（全文，highway 来源适用）

```
                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS

   APPENDIX: How to apply the Apache License to your work.

      To apply the Apache License to your work, attach the following
      boilerplate notice, with the fields enclosed by brackets "[]"
      replaced with your own identifying information. (Don't include
      the brackets!)  The text should be enclosed in the appropriate
      comment syntax for the file format. We also recommend that a
      file or class name and description of purpose be included on the
      same "printed page" as the copyright notice for easier
      identification within third-party archives.

   Copyright [yyyy] [name of copyright owner]

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.
```

### BSD-3-Clause（全文，highway 来源适用）

```
Copyright 2020 Google LLC

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its contributors
   may be used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

## `core-math` 来源的许可例外

本目录中下列 6 个交付文件派生自 CORE-MATH，按 **MIT** 发布（**不是** LGPL-2.1-or-later）；每个文件前 4 行统一为 `SPDX-License-Identifier` / 版权人 / 上游出处 / 许可全文位置提示，许可全文只放在本节。本目录其余文件仍按 LGPL-2.1-or-later；两套许可在本目录并存，不做“统一许可”处理。上游项目页：<https://core-math.gitlabpages.inria.fr/>。

| 文件 | SPDX | 上游出处 |
|---|---|---|
| `header/core-math.h` | MIT | CORE-MATH `src/binary32/cos/cosf.c` @ `f6c0c3704b636e511e896beb638288218a8d2425`（常量表 extern 声明与 `core_math_cosf_special` 类型） |
| `common/core-math/core-math-cosf-tables.c` | MIT | 同上（纯常量表定义 `core_math_cosf_ba`/`core_math_cosf_bb`/`core_math_cosf_tb`/`core_math_cosf_st`，由四格共享） |
| `cosf/core-math-cosf_m1.c` | MIT | 同上（LMUL m1 格的 RVV 标量向量化移植） |
| `cosf/core-math-cosf_m2.c` | MIT | 同上（LMUL m2 格） |
| `cosf/core-math-cosf_m4.c` | MIT | 同上（LMUL m4 格） |
| `cosf/core-math-cosf_m8.c` | MIT | 同上（LMUL m8 格，f32m4 半组拼装） |

MIT 许可证全文（取自 CORE-MATH 仓库 `LICENSE`，逐字）：

```text
The CORE-MATH code is distributed under the following license
(MIT license, https://spdx.org/licenses/MIT).

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## 例外：`rlibm` 来源为 MIT 许可（不属 LGPL-2.1-or-later 范围）

本来源（binary32 cosf）来自 MIT 许可的 The RLIBM Project，按 MIT 条件分发，不适用上文与
[COPYING.LIB](<COPYING.LIB>) 的 LGPL 条款。上游冻结身份：仓库
`https://github.com/rutgers-apl/The-RLIBM-Project.git`，commit
`a3673fda569a10a86333bf64041aad6fa8d26e96`。

### 交付文件、许可标识与上游出处

每个交付 `.c`/`.h` 的前 4 行都是同样的短头（SPDX + 版权行 + 上游出处 + 本文件指针），
许可证全文只在本节给出。

| 交付文件 | SPDX | 上游出处 |
|---|---|---|
| `header/rlibm.h` | `MIT` | rlibm `libm/cosf.c`（算法、`rlibm_cosf`/`cr_cosf` 语义）与 `libm/pi.h`（`sinpiMBy256TwoPi[512]`）；本文件只放说明注释与常量表 `extern` 声明 |
| `common/rlibm/rlibm-cosf-tables.c` | `MIT` | rlibm `libm/pi.h`：`sinpiMBy256TwoPi[512]`，改名为 `rlibm_cosf_table[512]`，纯数据定义（四个格共享一份） |
| `cosf/rlibm-cosf_m1.c` | `MIT` | rlibm `libm/cosf.c`：`_ZGV1Nxv_cosf` 入口与 LMUL1 向量核 |
| `cosf/rlibm-cosf_m2.c` | `MIT` | rlibm `libm/cosf.c`：`_ZGV2Nxv_cosf` 入口与 LMUL2 向量核 |
| `cosf/rlibm-cosf_m4.c` | `MIT` | rlibm `libm/cosf.c`：`_ZGV4Nxv_cosf` 入口与 LMUL4 向量核 |
| `cosf/rlibm-cosf_m8.c` | `MIT` | rlibm `libm/cosf.c`：`_ZGV8Nxv_cosf` 入口（按两个 f32m4 半组拼装）与 LMUL8 向量核 |

### 上游许可证全文（rlibm `LICENSE`，逐字）

```text
MIT License

Copyright (c) 2022 Santosh Nagarakatte, Jay Lim, Sehyeok Park, and
Mridul Aanjaneya, Rutgers Architecture and Programming Languages
(RAPL) Group

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

上游各源文件自带的通知（`libm/cosf.c` 文件头，逐字）把版权年份写作 2024：

```text
MIT License
Copyright (c) 2024 Sehyeok Park, Mridul Aanjaneya, and Santosh
Nagarakate, Rutgers Architecture and Programming Languages (RAPL)
Group
```

（上述 2024 行按上游原文照录；交付文件第 2 行的版权行采用这一条。）

- 改编方式：标量分支改为按范围掩码的向量列（f32 经 `vfwcvt` 拓宽为 f64）；40/168 位多字归约改为纯整数向量列并自建进位传播；查表改为按字节偏移的掩码 `vluxei64`；硬舍入点改为 `vmfeq.vf`/`vfmerge.vfm` 常量选择；双精度内部在 RNE 下计算，末段一次 `vfncvt` 按调用者 `frm` 收窄。未调用任何系统 libm。

## veclibm / logf（MIT）

本来源（binary32 `logf`）来自 Rivos veclibm，按 MIT 发布。交付文件前 4 行统一为 `SPDX-License-Identifier: MIT`、版权行、上游出处行与「Full license text: see ../LICENSES.md」；许可证全文只在本节给出。

- 上游身份：`thirdparty/veclibm` 子模块，commit `3082474e5333d8cb37068afea8a6c9d3762b32dd`；算法来源 `thirdparty/veclibm/include/rvvlm_logD.inc.h`（`F_VER2`，`RVVLM_LOGD_ATANH`）。上游只提供 binary64 `log`，本来源按 `type_source=f64`、`conversion=f64_to_f32` 重写为 binary32 `logf`（`MAN_LEN` 52→23、`EXP_BIAS` 1023→127；运行时只用 f32 向量指令，不调用也不截断 f64）。
- 许可正文副本：`thirdparty/veclibm/LICENSE`，sha256 `93f4f963968d7553611d430fd1468a820bedb154ef1aa6860d2e9ecab86e5474`（`LICENSES/MIT.txt` 是它的符号链接，同值）。
- 交付布局（函数优先）：`header/veclibm-logf.h`、`common/veclibm/veclibm-logf-tables.c`、`logf/veclibm-logf_m{1,2,4,8}.c`；四格均为 VLA-nomask 入口 `_ZGV{L}Nxv_logf`（L=1/2/4/8）。

MIT 许可证全文（取自上游 `LICENSE`，逐字）：

```text
MIT License

Copyright (c) 2023-2025 Rivos Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
