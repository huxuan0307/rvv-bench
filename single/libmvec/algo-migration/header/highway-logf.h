/* SPDX-License-Identifier: Apache-2.0 OR BSD-3-Clause */
/* Copyright (C) 2020 Google LLC */
/* Derived from google/highway @ c7e9bed0ac0506357007d52d2eae0f3880ab19d6, hwy/contrib/math/math-inl.h */
/* Full license text: see ../LICENSES.md */

/* highway logf: the shared constant data and the delivery notes of the four
   scalable-VLA unmasked RVV cells logf/highway-logf_m{1,2,4,8}.c.

   This header declares the one table that the four cells share: the
   LogPoly<float> coefficients k0..k3 of
   math-inl.h:1048 (definition in common/highway/highway-logf-tables.c,
   compiled once into the per-source support object).  Every other constant of
   the algorithm is a literal of each cell, because each cell is a
   self-contained translation unit: the four cells must stay independently
   editable and must not call or include one another's core.  The only things
   they share are this pure-constant table and the licence header.

   Upstream provenance
   -------------------
   google/highway @ c7e9bed0ac0506357007d52d2eae0f3880ab19d6,
   hwy/contrib/math/math-inl.h:
     impl::LogImpl<float>::Log2p1NoSubnormal  (:1038)
     impl::LogImpl<float>::LogPoly            (:1048)
     impl::Log<D, V, kAllowSubnormals=true>   (:1239)
     Log<D, V>                                (:2364)
   The algorithm is the musl log.c reduction (upstream cites it at :1241)
   written in Highway's portable vector vocabulary.  Upstream documents
   "Max Error: ULP = 4" and "Valid Range: float32(0, +FLT_MAX]" (:2356-2362);
   it has no branch for x <= 0, Inf or NaN, so those inputs are outside its
   contract and this port supplies them itself (see below).

   Licence
   -------
   Upstream math-inl.h is dual-licensed: its two SPDX declarations mean
   Apache-2.0 OR BSD-3-Clause, at your choice (the upstream LICENSE opens with
   "dual-licensed under your choice of either the Apache License 2.0 or the
   BSD 3-Clause License").  This port is distributed under either of those
   terms, at your choice; the Apache-2.0 and BSD-3-Clause full texts are in
   ../LICENSES.md.  The musl log.c reduction cited at :1241 is MIT-licensed;
   its attribution and notice are kept here:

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

   Accuracy
   --------
   The port keeps the upstream operation order and the upstream fused
   operations (one vfmacc per MulAdd, one vfmsac per MulSub, one vfdiv for
   z), so its error is the upstream error, not a new one: the same 4-term
   polynomial on the same reduction.  The target ULP evidence is produced by
   the accuracy harness, not claimed here.

   State contract (acceptance spec §5)
   -----------------------------------
   * errno is never written; no CSR (frm, fflags, fcsr) is written either, so
     the caller's rounding mode and the sticky flags other than the ones the
     required result itself raises are preserved.  The entry rounds with the
     caller's frm, as the upstream float arithmetic does under RNE.
   * Special values are returned from an explicit bit-pattern merge after the
     sanitised arithmetic; the flag-raising operations (the one discarded
     division probe) are on a separate path and never feed the return value.
   * Required sticky flags, per lane: +-0 -> DZ and -Inf; negative finite,
     -Inf and sNaN -> NV and quiet NaN; +Inf -> +Inf with no flag; qNaN ->
     quiet NaN with no flag; x == 1 -> +0 with no flag; every other positive
     finite -> NX from the final fused rounding.  See the four cells for the
     exact instruction sequence.

   特殊路径对照（上游 -> 迁移；每条给出上游位置与对应迁移位置）
   --------------------------------------------------------------
   - 上游 hwy/contrib/math/math-inl.h:1279 迁移 logf/highway-logf_m1.c:239 : 次正规 lane 先乘 kScale=2^25（精确缩放），再把 -25 并入指数；非次正规 lane 乘的是精确的 1.0。
   - 上游 hwy/contrib/math/math-inl.h:1286 迁移 logf/highway-logf_m2.c:145 : exp = (exp_bits>>23) - 0x7F + exp_scale；exp_scale 只对次正规 lane 取 -25。
   - 上游 hwy/contrib/math/math-inl.h:1056 迁移 logf/highway-logf_m4.c:162 : LogPoly(z) = MulAdd(MulAdd(k2,z4,k0), z2, Mul(MulAdd(k3,z4,k1), z4))，每个 MulAdd 一条 vfmacc。
   - 上游 hwy/contrib/math/math-inl.h:1301 迁移 logf/highway-logf_m8.c:178 : 最终 MulSub(exp, kLn2Hi, ...) 一条 vfmsac，前面 MulSub(z, ym1-lp, exp*kLn2Lo) 也是一条 vfmsac。
   - 上游 hwy/contrib/math/math-inl.h:1294 迁移 logf/highway-logf_m2.c:152 : kLowerBits 在 f32 为 0，外层 Or 恒等；y = bitcast(Add(exp_bits & kManMask, kMagic))，内层是整数加法（不是按位或）。
   - 上游 hwy/contrib/math/math-inl.h:2359 迁移 logf/highway-logf_m1.c:206 : 上游有效域为 float32(0,+FLT_MAX]，无特殊值分支；迁移用一条无符号比较把 x<=max_subnormal 与 x>=+Inf 的 lane 全部转入冷路径，再由位型合并给出特殊值结果。

   置旗探针登记
   -------------
   置旗探针 hw_flag_probe：结果丢弃（只被空 asm 语句 `asm volatile ("" :: "vr"(hw_flag_probe))` 消费，不进入返回或任何输出位型）。它只在冷路径出现：默认 1/1 精确，DZ lane 用 1/0，NV lane 用 0/0；最后一次乘 1.0 也是精确的，仅用于让静态检查把这条算术探针识别出来。

   表项登记
   --------
   上游 LogPoly<float> 常量数=4（k0..k3，且 common 的数组维度也是 4），
   即 `表项数=4` 与 `常量数=4` 指向同一张表。 */

#ifndef LIBMVALGO_HEADER_HIGHWAY_LOGF_H_
#define LIBMVALGO_HEADER_HIGHWAY_LOGF_H_

#include <stdint.h>

/* LogPoly<float> coefficients k0..k3, exact binary32 values; the table has
   4 entries (常量数=4) and is defined once in
   common/highway/highway-logf-tables.c. */
extern const float highway_logf_poly[4];

#endif /* LIBMVALGO_HEADER_HIGHWAY_LOGF_H_ */
