# 实验候选：cosf f32 九源迁移

`single/libmvec/algo-migration/` 是 rvv-bench 中的独立 benchmark 实验快照，用来归档、筛选和测量 libmvec 候选实现：它不修改已安装的库，也不是 glibc/GCC 的正式 SDK 或发布物。本目录的 binary32 交付有两个函数：`cosf`（九源）与 `logf`（Rivos veclibm）；`expf` 只有 harness 登记，没有迁移交付。`cosf` 交付覆盖九个上游来源：`glibc`、`x86_svml`、`arm_advsimd`、`arm_sve`、`sleef_3.5ulp`、`amd_aocl`、`highway`、`core-math`、`rlibm`。每个来源构建出一个可显式链接的静态归档，交给延迟、吞吐和精度三套框架使用；构建成功只说明编译、链接与符号契约成立，不说明数值、ABI 或性能已经验收。

## 目录布局（九源统一，函数优先）

九个来源使用同一套单层、函数优先布局：

```text
algo-migration/
├── header/<来源>.h                       # 许可短头、出处/算法说明、常量表 extern 声明
├── common/<来源>/<来源>-cosf-tables.c    # 四格共用的纯常量表；构建时编成 support 对象
├── cosf/<来源>-cosf_m{1,2,4,8}.c         # 每格一个自包含 TU，只 include ../header/<来源>.h
├── COPYING.LIB                           # LGPL-2.1-or-later 正文
├── COPYING.BSL-1.0                       # SLEEF 来源的 BSL-1.0 正文
├── LICENSES.md                           # 逐来源许可、出处与交付文件登记
├── entries/<函数>/...                    # 旧布局（十函数 glibc 候选等），仍被构建器支持
└── kernels/<函数>/...                    # 旧布局（十函数 glibc 候选等），仍被构建器支持
```

- `header/<来源>.h` 只放说明和常量表的 `extern` 声明，不放实现、不放逐格开关宏。
- `common/<来源>/<来源>-cosf-tables.c` 是纯常量数据单元，符号统一加 `<来源>_cosf_` 前缀；四个格文件只引用、不各自复制，因此归档里只有一份表。
- `cosf/<来源>-cosf_m{1,2,4,8}.c` 是四个彼此独立的翻译单元：每格只定义自己的 `_ZGV{L}Nxv_cosf`，不引用别的格，也不共享 `*_impl.h`。m4/m8 需要 f64 工作类型时，格内自行加宽或拆成两个半区，不降级成多次 m1/m2 调用。
- `entries/cosf/glibc_m{1,2}.c` 这两个旧模板保留：它们是旧归档构建器（`script/build_oldarchive.py`）十函数 glibc 候选的一部分，cosf 九源正式交付不经过它们；新旧布局在同一目录并存，由构建参数选择。
- `entries/<函数>/` + `kernels/<函数>/` 双层布局仍被统一构建器兜底支持（函数优先文件不存在时才走它），非 cosf 函数继续使用该布局；cosf 九源已全部迁到上述函数优先布局。

## binary32 logf 候选布局

`logf` 与 `cosf` 并列使用同一套函数优先布局，`script/migration/build_candidate_archive.py` 已支持：`header/<来源>-logf.h`、`common/<来源>/<来源>-logf-tables.c`、`logf/<来源>-logf_m{1,2,4,8}.c`（四格 VLA-nomask 入口 `_ZGV{L}Nxv_logf`）。逐源许可与出处见 [LICENSES.md](LICENSES.md)；构建用 `--functions logf --lmuls 1,2,4,8`。本目录不含 `expf` 的迁移交付：`expf` 只在前置提交里带 harness 登记与内部测试契约（`tests/unit/batch01_unit.c` 的冻结语义输入、`expf-unit.h` 语料），不走本目录的候选构建。

## 调用与外置语料契约

候选归档对三套框架都只是显式链接的静态库；框架不读候选目录内部状态，也不从任务编号推断输入：

- 配对延迟/吞吐：`script/latency/build_latency.py --protocol paired --functions <函数名> --math-archive <归档> --data-dir <冻结输入目录> --header-sha-file <冻结输入目录>/SHA256SUMS`。`--functions` 必填（构建器与 `script/latency/iterate_paired.py` 都不隐式选函数）；binary32 家族追加 `--lmuls 1,2,4,8 --cells vla-nomask`。
- 精度：`script/accuracy/rounding_accuracy.py run --gcc … --archive … --scalar-libm … --headers-dir <冻结 unit 语料目录> --build-dir … --run-dir … --role candidate --functions logf --nx-only --lmuls 1,2,4,8 --samples <N>` 采集（片段，公共必填选项如工具链、候选归档、构建与运行目录以 `…` 省略；`logf-unit.h`：`DATA_COUNT` 100608、2 条语义输入来自 `tests/unit/batch01_unit.c`）。`analyze` 产出逐 lane CSV 后，用 `script/accuracy/mpfr_accuracy.py <lanes.csv> --cell-gate --complete <COMPLETE.csv> --oracle-dir <同一冻结目录> --functions logf --lmuls 1,2,4,8 --samples <N> --groups <groups.csv.gz> --semantics <batch01_unit.c> --out-dir <目录>` 判 1.0/3.5 ULP 双门：`expf`/`logf` 语料无语义表，cell 门强制 `--groups`（须与采集注册的 groups 摘要一致）并要求 `--semantics` 指向 `tests/unit/batch01_unit.c`。两处都要显式 `--functions logf`：`rounding_accuracy.py` 的默认函数集为空，`mpfr_accuracy.py` 的 cell 门默认只到 `cosf`。
- 外置语料：性能头是 `<函数>.h`（如 `logf.h`，8 位十六进制字加 `U` 后缀），经 `build_latency.py --data-dir/--header-sha-file` 传入；精度 unit 头是 `<函数>-unit.h`（如 `logf-unit.h`），经 `rounding_accuracy.py --headers-dir` 与 `mpfr_accuracy.py --oracle-dir` 传入。语料不入库，构建与测量只核对 SHA256，不复制或改写。

## 九个 cosf 来源

表中 `来源` 同时是构建时 `--variant` 的取值；`四格形态` 指 m1/m2/m4/m8 四个 LMUL 格；`交付文件` 均相对本目录，每源为 1 个头文件、1 个常量表单元和 4 个格文件。

| 来源 | 算法 / 上游出处 | 四格形态（m1/m2/m4/m8） | 许可 | 交付文件 |
|---|---|---|---|---|
| `glibc` | GNU libc `sysdeps/ieee754/flt-32/s_cosf.c`、`s_sincosf.h`、`sincosf_poly.h`（`TOINT_INTRINSICS == 0` 分支）的 RVV 加宽改写 | 四格 VLA 无掩码、各自自包含；m1/m2 热冷叶子拆分 + Estrin + `vfmacc`，m4 Horner + `vfmadd`，m8 `vfmacc`；m4 以 f32m4 加宽到 f64m8，m8 拆两个 f32m4 半区 | LGPL-2.1-or-later | `header/glibc.h`、`common/glibc/glibc-cosf-tables.c`、`cosf/glibc-cosf_m{1,2,4,8}.c` |
| `x86_svml` | GNU libc `sysdeps/x86_64/fpu/multiarch/svml_s_cosf{4,8,16}_core_{sse4,avx2,avx512}.S` 与 `sysdeps/x86_64/fpu/svml_s_trig_data.S` 的 FMA 路径；ifunc 分派器不迁移 | 四格同构的 VLA 无掩码自包含 TU；三段 π 约简 + SVML 多项式；绝对值超界 lane 由格内内联的 Payne–Hanek 冷路重算；m4/m8 热体拆成叶子函数 | LGPL-2.1-or-later | `header/x86_svml.h`、`common/x86_svml/x86_svml-cosf-tables.c`、`cosf/x86_svml-cosf_m{1,2,4,8}.c` |
| `arm_advsimd` | GNU libc `sysdeps/aarch64/fpu/advsimd/cosf.c` 与 `v_trigf_fallback.h`，glibc revision `083fdd7664c8b5ffba0e24d3e099ab26f8611829` | 四格 VLA 无掩码；快域（绝对值小于 2^20）三段约简 + 多项式，特殊域用 4/π 双字表 Payne–Hanek、八分象限查表与角度合成；m1/m2/m4 单入口 + Estrin，m8 分流入口 + Horner | LGPL-2.1-or-later | `header/arm_advsimd.h`、`common/arm_advsimd/arm_advsimd-cosf-tables.c`、`cosf/arm_advsimd-cosf_m{1,2,4,8}.c` |
| `arm_sve` | GNU libc `sysdeps/aarch64/fpu/sve/cosf.c` 与 `sv_trigf_fallback.h`，上游提交 `083fdd7664c8b5ffba0e24d3e099ab26f8611829` | 四格 VLA 无掩码；`rint(x*2/pi+shift)` 三段 `neg_pio2` 约简，SVE 的 `FTSSEL`/`FTSMUL`/`FTMAD` 链用 RVV 掩码选择、符号位异或与融合乘加重写；m1/m2/m4/m8 分别为符号异或+Estrin、掩码注入+Estrin、符号异或+Horner、掩码注入+Horner | LGPL-2.1-or-later | `header/arm_sve.h`、`common/arm_sve/arm_sve-cosf-tables.c`、`cosf/arm_sve-cosf_m{1,2,4,8}.c` |
| `sleef_3.5ulp` | SLEEF commit `7623d6cfa2712462880fa63a4d0f0b5f775d1a83` 的 `src/libm/sleefsimdsp.c`（`xcosf`，内部 u35 / 3.5 ULP）、`misc.h`、`df.h`、`helperrvv.h`、`rempitab.c`，`ENABLE_FMA_SP` | 四格各为独立实现单元；双字 (hi,lo) 拆成两个同 LMUL 寄存器而不是上游 `vfloat2`，因此 m4/m8 不落到不存在的 f32m16；多项式、π/2 分段常量与约简层级同上游；仅在调用者 `frm` 非 RNE 时临时写 RNE 并恢复 | BSL-1.0 | `header/sleef_3.5ulp.h`、`common/sleef_3.5ulp/sleef_3.5ulp-cosf-tables.c`、`cosf/sleef_3.5ulp-cosf_m{1,2,4,8}.c` |
| `amd_aocl` | AMD AOCL（aocl-libm-ose）commit `155b5ab00879dd0d4fcf89aa602415ced5546218` 的 `src/optimized/vec/vrs4_cosf.c`、`vrs8_cosf.c` 快路，加标量 `cosf.c`、`remainder_piby2_f.h` 冷路；未采用 4 ULP 的 AVX-512 `vrs16` | 四格 VLA 无掩码；快域（绝对值不超过 5,000,000）走 Estrin 九次奇多项式与符号异或；超界 lane（含 Inf/NaN）整寄存器存回后逐 lane 标量重算；m4/m8 是正式交付格 | BSD-3-Clause | `header/amd_aocl.h`、`common/amd_aocl/amd_aocl-cosf-tables.c`、`cosf/amd_aocl-cosf_m{1,2,4,8}.c` |
| `highway` | google/highway commit `c7e9bed0ac0506357007d52d2eae0f3880ab19d6` 的 `hwy/contrib/math/math-inl.h` binary32 `Cos`；另加本目录自写的全域 Payne–Hanek 缩程与特殊值语义 | 四格 VLA 无掩码；0 < 绝对值 < 39000 走四段 Cody–Waite + 四项 minimax 正弦多项式，绝对值不小于 39000 走 Payne–Hanek；±0 返回 1，Inf/NaN 返回 quiet NaN；任一 lane 进入特殊路径则整寄存器改走逐 lane 标量，入口进 RNE 并在返回前恢复 | Apache-2.0 AND BSD-3-Clause | `header/highway.h`、`common/highway/highway-cosf-tables.c`、`cosf/highway-cosf_m{1,2,4,8}.c` |
| `core-math` | CORE-MATH commit `f6c0c3704b636e511e896beb638288218a8d2425` 的 `src/binary32/cos/cosf.c`（标量正确舍入实现 `cr_cosf`） | 四格 VLA 无掩码；f32 先加宽到 f64，在 f64 域做 π/16 约简、`tb[]` 查表与多项式；绝对值小于 2^-11 走 `0.5f*fmaf(x,-x,2)`，绝对值大于 2^26 或 Inf/NaN 走每 lane 标量 `rbig()`；m8 因 f64m8 上限拆两个 f32m4 半区 | MIT | `header/core-math.h`、`common/core-math/core-math-cosf-tables.c`、`cosf/core-math-cosf_m{1,2,4,8}.c` |
| `rlibm` | The RLIBM Project commit `a3673fda569a10a86333bf64041aad6fa8d26e96` 的 `libm/cosf.c`、`libm/pi.h` | 四格 VLA 无掩码；标量正确舍入实现按 lane 向量化，f64 域多字归约 + `sin(k*pi/256)` 的 512 项表，末段一次窄化回 f32；m8 由两个 f32m4 半区拼成 | MIT | `header/rlibm.h`、`common/rlibm/rlibm-cosf-tables.c`、`cosf/rlibm-cosf_m{1,2,4,8}.c` |

## 九个来源的要点与差异

与旧交付归档不同：九源统一改为每格自包含、常量表共享、无逐格开关；旧交付的 `entries/` + `kernels/` 双层与按格开关不再用于 cosf。下面只列各来源独有的关键点。

- `glibc`：唯一从标量 `s_cosf.c` 加宽而来的来源。m4 保留 Horner 是实测选择（该格 Estrin 分组与热冷拆分都更慢），m8 没有 f64m16，所以拆两个 f32m4 半区各跑 f64m8 再写回；m1/m2 还额外导出 array 壳与定长入口，只被记录、不属于本目录的符号契约。
- `x86_svml`：直接移植 SVML 汇编内核的 FMA 路径与定点 2/π 表，ifunc 的分派逻辑属于 x86 特有选择，不迁移；超界处理不调用标量 libm，而是每格内联自己的 Payne–Hanek。
- `arm_advsimd`：AdvSIMD 元素运算几乎一一映射到 RVV，主要改写是三处结构：常量传输从 `vld1q_f32` + `vfmaq_laneq_f32` 改成标量广播，`load_datablock`/`sin_cos_lookup` 的 lane 转置改成 `vluxei32` 索引 gather，`vbslq_f32` 的逐位选择按语义替换成 `vmerge` 或显式整数掩码；上游给出的 1.31/1.43 ULP 是 AArch64 观察值，RVV 值另行测量。
- `arm_sve`：SVE 三条三角函数指令没有 RVV 对应指令，这里用普通算术和整数位选择重建同样的象限/符号/多项式语义；NaN/Inf 不进入特殊域选择，最终返回快路算出的 NaN（与上游返回一致）。
- `sleef_3.5ulp`：`u35` 只是上游对 3.5 ULP 的标称，不是本目录的实测结论；双字值拆成两个同 LMUL 寄存器使同一份算法正文能覆盖 m1–m8；唯一对舍入模式敏感的是一处浮点转整数，入口在 `frm` 非 RNE 时临时切换。
- `amd_aocl`：`vrs4` 与 `vrs8` 两个快路文件算法和常量相同，因此四格共用同一核形状；冷路保留 AOCL 的 `COSF_ARG_MAX = 5000000` 划分与逐 lane 标量重算，m4/m8 不是实验材料。
- `highway`：上游只定义有效输入域，本目录自写了全域 Payne–Hanek、±0/Inf/NaN 语义和“任一 lane 特殊就整寄存器标量兜底”的策略，以避免被屏蔽 lane 产生伪异常标志。
- `core-math`：不是既有向量实现的移植，而是把标量正确舍入 `cr_cosf()` 按 lane 向量化；RVV 没有 `frintn`，参考实现的 `roundeven_finite()` 用 RTZ 转换加平局修正重建，因此不依赖动态舍入模式。
- `rlibm`：同样从标量正确舍入实现向量化，重点是 f64 域的多字归约、512 项表与最终一次窄化；正确舍入发生在调用者的舍入模式下，内部主体在 RNE 下计算。

## 构建（唯一正式入口）

在 rvv-bench 根目录执行，`OUT` 必须是源码目录之外的**全新**输出目录：

```sh
python3 -B single/libmvec/script/migration/build_candidate_archive.py \
  --variant <来源> \
  --source single/libmvec/algo-migration \
  --functions cosf --lmuls 1,2,4,8 \
  --gcc "$RV64_GCC" --output "$OUT"
```

- 产物是 `OUT/libmvec-<来源>.a` 与 `OUT/manifest.json`；manifest 记录源码快照（含 `README.md` 与 `COPYING.LIB`）、工具身份、编译命令、归档成员、导出符号以及 `support`/`support_objects`。
- `--variant` 是自由字符串，只决定 `libmvec-<来源>.a` 的归档名与 `common/<来源>/` 的查找目录，不会自动推断来源；`--source` 必须指向本目录或同布局的 coder 树，工具链和输出都显式给出。
- `common/<来源>/*.c` 会被自动发现，各自编成一个 support 对象（`-mrvv-max-lmul=m1`）并排在归档最前，不需要再传 `--support`；格对象随后入归档。
- 编译选项含 `-O2 -march=rva23u64 -mabi=lp64d -mcmodel=medany -mrvv-vector-bits=scalable -mrvv-max-lmul=m<L> -frounding-math -ftrapping-math -fno-math-errno -fno-common -Wall`；`-mcmodel=medany` 是归档链接进裸机镜像所必需的。
- 工具要求：Python 3.10+；支持 RVV 1.0 和 `-mrvv-max-lmul` 的 RV64 GCC；同目录有 `ar`、`gcc-nm`、`readelf`。
- 只编译，不运行目标、不启动模拟器、不安装或修改任何库；`--help` 不写文件；输出目录已存在或位于源码树内会被拒绝。
- 构建期间会前后核对源码、快照、构建器和工具哈希；源文件、依赖或工具发生变化即失败，失败打印 `ARCHIVE_REJECTED` 并返回非零，不能把被拒的构建当成候选。
- 旧布局兜底仍保留：函数优先文件不存在时，构建器查 `entries/<函数>/<来源>_m<格>.c` 与 `kernels/<函数>/`；`cosf` 九源与 `logf` 候选都走函数优先布局，其余旧候选继续使用兜底。

## 符号与接口约定

- 每个格恰好导出一个带 `[VARIANT_CC]` 的已定义全局函数 `_ZGV{L}Nxv_cosf`，其中 L = 1/2/4/8，N = 16/L；参数与返回值是 16 字节向量类型，四格分别对应 LMUL1/2/4/8。
- 符号名里的 `N = 16/L` 是 16 字节向量约定，不绑定具体 VLEN；运行时每格的实际 lane 数由 `vsetvlmax` 得到的 VL 决定。
- 九源的四格入口都是 VLA 无掩码形式：编译期 `-mrvv-vector-bits=scalable`，没有 `_len` 参数，入口内部用 `vsetvlmax` 取满 VL，调用约定为 `riscv_vector_cc`。
- 构建器逐格核对 `gcc-nm` 与 `readelf`：请求格必须恰好定义一次且为 `FUNC GLOBAL` + `[VARIANT_CC]`；同一 TU 额外导出的定长入口、array 壳或内部辅助符号只记录（`glibc` 的 m1/m2 就有），但归档里出现未请求 LMUL 的 `_ZGV{L}Nxv_cosf` 会被当作错格拒收。
- 四个格文件不互相引用；共享的只有 `common/<来源>/` 里的只读常量表。归档没有 `main()`，测试入口仍在三套测试框架中。
- 归档成员顺序固定为 support 对象在前、格对象在后，构建器会读回 `ar t` 核对；成员顺序本身也是构建契约的一部分。

## 旧布局来源（保持原状）

本轮函数优先交付覆盖 `cosf`（九源）与 `logf`（veclibm）；其余候选继续使用旧布局和旧接口，不在本轮改写：

- `glibc` 旧候选：double `sin`/`cos`/`log`/`exp`/`pow` 与 binary32 `sinf`/`cosf`/`logf`/`expf`/`powf`（十函数；其中旧 `cosf` 模板只作为 `build_oldarchive.py` 的兼容编译单元保留，cosf 正式候选见九源函数优先布局）。它们仍是 m1/m2、定长/Nx 的**无掩码** `_ZGV` 定义，另有旧 array 入口（如 `expvec_m1`），没有掩码入口和私有 `_len` 入口。
- 其中 `sin`/`cos`/`sinf`（以及旧布局的 `cosf` 模板）的算法仍由共享的 `kernels/common/trigvec_impl.h`、`trigfvec_impl.h` 参数化，因此没有各自的 `kernels/<函数>/glibc.c`，入口直接包含共享核；cosf 九源函数优先交付不依赖这两个头，也不依赖 `kernels/common/sincosfvec_data.c`。
- `kernels/common/` 仍为旧入口提供 `newlib.h`、`scalar_tables.h`、`trigvec_data.c/.h`、`trigvec_impl.h`、`trigfvec_impl.h`、`sincosfvec_data.c`、`expfvec_data.c`、`f32_m8_shell.inc.h`、`unary_entries.inc.h`；这些共享文件不进入 cosf 九源的编译路径。
- `kernels/<函数>/glibc_lmul48.c` 仍是若干非 cosf 函数的 m4/m8 实验材料，默认不参与构建；本次迁移没有改变这一口径。
- `arm` 四函数 `atan`/`atan2`/`acos`/`log10`：每个函数有 m1/m2、定长/Nx、有掩码/无掩码共八个 `_ZGV` 定义；`atan2` 参数顺序是 `y,x`，带掩码入口在整数域清理 inactive 输入，适配器进入 RNE 后恢复调用者的 `frm`；`atan2` 的有效零对仍可能在通用路径执行 `0/0` 并置 INVALID，尽管返回位随后被修正。
- 这些旧布局候选仍由旧入口构建器产出（`script/build_oldarchive.py` 以及 `script/migration/` 下的 ARM 四函数构建器），与 cosf 的 `build_candidate_archive.py` 是两条独立路径；`kernels/common/` 只为旧入口保留，cosf 九源归档不编入它。

## 验证与边界

交叉链接不等于运行验收。本目录的构建只覆盖源码快照、编译、归档成员和导出符号；以下都必须另行取证：

- 精度：ULP、特殊值（±0、次正规、Inf/NaN）、errno 和浮点 flags，需用冻结语料与真值参考判定，不能用归档构建成功代替。
- ABI：`[VARIANT_CC]` 符号存在只说明调用约定标记正确；完整的 PCS、掩码副作用、定长/array 入口和消费者 `frm` 行为都要单独验证。
- 消费者 LTO 与 RTL 性能：构建器不审计最终链接后的代码，也不测周期；性能结论只能来自同一模拟器、同一配置的独立运行。

三套框架各自持有 `main()`，本目录只提供数学实现；归档通过显式参数接入，测试框架不会从历史目录自动寻找候选或标量库。

测试入口与显式接入方式：

- 配对延迟构建器：[`../latency/README.zh.md`](../latency/README.zh.md)，用 `--math-archive "$OUT/libmvec-<来源>.a"` 显式替换候选归档（并给出 `--candidate-id` 标识来源）。
- 吞吐构建器：[`../throughput/README.md`](../throughput/README.md)，同样用 `--math-archive` 传入候选归档。
- 精度框架：[`../tests/README.md`](../tests/README.md)，`rounding_accuracy.py` / `frm_observe.py` 用 `--archive` 传入候选归档，标量参考用 `--scalar-libm` 另行给出。
- 快速迭代流程与快档/正式档边界：[`../FAST-ITERATION.zh.md`](../FAST-ITERATION.zh.md)。

## 许可与出处

- 许可正文：LGPL-2.1-or-later 见 [`COPYING.LIB`](COPYING.LIB)；SLEEF 来源的 BSL-1.0 另见 [`COPYING.BSL-1.0`](COPYING.BSL-1.0)。逐来源的完整正文、版权、上游 commit 和交付文件清单见 [`LICENSES.md`](LICENSES.md)。
- 许可映射：`glibc`、`x86_svml`、`arm_advsimd`、`arm_sve` 为 LGPL-2.1-or-later；`sleef_3.5ulp` 为 BSL-1.0；`amd_aocl` 为 BSD-3-Clause；`highway` 为 Apache-2.0 AND BSD-3-Clause；`core-math`、`rlibm` 为 MIT。
- 每个交付文件的前 4 行是短许可头（SPDX、版权、上游出处、全文位置）；九个来源分属不同许可族，彼此是独立翻译单元，不因同目录并存而改变各自许可。
- 旧 README 的“默认 LGPL-2.1-or-later”只适用于非 cosf 旧来源；cosf 九源按上表逐源许可分发，不能把整个目录笼统当成 LGPL。
- 上游出处逐源见上表；没有明确上游 commit 的来源按上游实现名记录（GNU libc 树内 SVML 汇编、glibc advsimd/sve、AOCL、SLEEF、highway、CORE-MATH、rlibm）。与旧交付归档的差异不按旧 sha 记账，原因见上表与各来源条目。
