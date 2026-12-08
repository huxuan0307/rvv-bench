/* SPDX-License-Identifier: BSL-1.0 */
/* Copyright (C) 2010-2025 Naoki Shibata and contributors */

/* 四格 sleef_u35 logf 共用的纯常量表。来源：SLEEF src/libm/sleefsimdsp.c
   xlogf（commit 7623d6cfa2712462880fa63a4d0f0b5f775d1a83）。完整许可正文见
   ../../COPYING.BSL-1.0（与上游 LICENSE.txt 逐字节相同）。 */

/* 纯数据：没有代码、没有状态、运行时不做任何浮点运算，因此链接本文件不会
   引入额外的浮点异常或舍入。四格通过 ../../header/sleef_u35-logf.h 的 extern
   声明按下标读取，表项顺序与上游语句出现顺序一致；每项写上游常量的十六进制
   位型，注释保留上游的十进制写法。上游 xlogf 没有分段查表，本表就是它全部的
   可共用常量，常量数=10。 */

#include "../../header/sleef_u35-logf.h"

const float sleef_u35_logf_c[SLEEF_U35_LOGF_CONST_COUNT] = {
  /* t = vcast_vf_f(0.2392828464508056640625f) */
  0x1.ea0d20p-3f,
  /* vcast_vf_f(0.28518211841583251953125f) */
  0x1.2406c8p-2f,
  /* vcast_vf_f(0.400005877017974853515625f) */
  0x1.999b24p-2f,
  /* vcast_vf_f(0.666666686534881591796875f) */
  0x1.555556p-1f,
  /* vcast_vf_f(2.0f) */
  0x1p1f,
  /* vcast_vf_f(0.693147180559945286226764f)：该十进制在 f32 下收窄到 0x1.62e430p-1 */
  0x1.62e430p-1f,
  /* vcast_vf_f(1.0f/0.75f) */
  0x1.555556p+0f,
  /* (float)(INT64_C(1) << 32) * (float)(INT64_C(1) << 32)，即 2^64 */
  0x1p64f,
  /* 迁移新增：大数半值归约用的 0.5f（见 header 的「特殊路径对照」第 3 行） */
  0x1p-1f,
  /* vcast_vf_f(1.0f)，用于 (m - 1) / (1 + m) */
  0x1p0f,
};
