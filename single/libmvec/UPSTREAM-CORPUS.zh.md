# glibc / SLEEF 共享输入语料

[生成器](script/generate_upstream_corpus.py)把指定 glibc 向量 ABI 对应的上游输入冻结为 f32/f64 位型，并给每一点附 RNE 参考值。它也支持用同一格式生成 SLEEF 风格的区间负载。**语料生成不是精度验收，导出头文件也不表示 RVV 入口已注册或已实测。**

## 最小用法

依赖 Python 3.10+、LP64 宿主、MPFR 4.2+ 共享库和相应操作符号；不联网，不需要 RISC-V 工具链、编译器或仿真器。执行位置不限；下例从 rvv-bench 根目录运行。三项输入都由调用方提供，`OUT` 的父目录须已存在。

```sh
GLIBC=/absolute/path/to/locked-glibc
LOCK=/absolute/path/to/recipe-bundle
OUT=/absolute/path/to/new-upstream-corpus
python3 -B single/libmvec/script/generate_upstream_corpus.py \
  --glibc-root "$GLIBC" --recipes "$LOCK/recipes.tsv" --output "$OUT"
(cd "$OUT" && sha256sum -c SHA256SUMS)
```

如果系统无法自动找到共享库，显式传 `--mpfr-library /absolute/path/to/libmpfr.so`。工具只读输入，拒绝覆盖已有输出；在输出父目录下暂存，全部完成后才发布。可用 `--help` 查看参数，不会加载 MPFR 或生成文件。

## 输入契约

`--recipes` 指向配方表，同目录须有 `sources.tsv` 和 `meta.tsv`。输入均为 UTF-8、LF 结尾、纯制表符分隔（不启用引号转义和注释）；以下是列顺序：

| 表 | 列与含义 |
|---|---|
| `sources.tsv` | `id` 来源标识、`kind` 来源类别、`path` 相对路径、`revision` 完整源码提交标识、`sha256` 文件字节哈希。`abi` / `glibc-vector` / `glibc-scalar` 路径相对 `GLIBC`；`reference` 相对配方目录。工具核对文件字节、检查 glibc 来源锁定到同一版本；配方维护者另行复核这些字节确实属于所登记的提交。 |
| `meta.tsv` | `name` 去掉 `_ZGV…_` 前缀后的带精度名、`precision`（`f32`/`f64`）、`args` 和 `results`（逗号分隔、调用次序）、`mpfr_ops`（不含 `mpfr_` 前缀）、`rule`（可空；`rsqrt`、`powr` 需要填写同名契约）、`alias_of`（可空）。函数集合与提供的 ABI 清单并集一致，只接受此工具支持的实数数学签名。普通单输出名为 `value`，`atan2`/`atan2pi` 输入为 `y,x`，`sincos` 为 `x` → `sin,cos`；`rsqrt` 用 `rec_sqrt`。`logp1[f]` 通过 `alias_of` 指向 `log1p[f]`，别名行不填操作和规则。 |
| `recipes.tsv` | `id` 工作负载标识、`name` 对应函数、`kind`（`replay` 或 `lcg52`）、`sources`（逗号分隔的来源 ID）、`group`（精确分组名，无名为空）、`lo`/`hi`、`seed`（带 `0x` 的无符号 64 位十六进制数）、`count`（正样本数）、`header_limit`（可空，兼容头的编码步距限值）。每个非别名函数至少有一份 `replay`。 |

- `replay` 只读一个 glibc `<name>-inputs`。读取指定组的**有序前缀**，保留参数元组，不跨组凑点。`lo`、`hi`、`seed` 留空。按 `## args`/`## ret` 检查类型；`sincos` 的两个输出指针不是输入。数值支持十/十六进制浮点（无后缀作 `double`、`f/F` 后缀作 `float`），也支持普通十进制整数和 `NAN`/`INFINITY`。不求值 C 表达式或预处理宏；不做 x86_64/AArch64 驱动的 lane 打包或截断。
- `lcg52` 带同一版本的 `reference` 来源，`group` 为空。每组重置种子，按行依次抽取所有参数；每次用 LCG 状态高 52 位映射到 `[0,1)`，上下界及每一步插值以非融合的 f64 RNE 计算，最后才转 f32。这是共享输入配方，不复刻原 SLEEF 双参数逐向量填充、lane 布局或计时循环。区间和种子由配方给定，不从上游 C++ 自动提取；配方维护者须核对并登记来源。

## 输出与消费

- `abi-coverage.tsv`：按带精度名记录签名、包含该名的 ABI 来源、别名及对应语料。`groups.tsv` 逐组列出配方字段、输入 SHA、数据文件、可选兼容头及各类别参考值计数。双输出函数每行计两个参考值。
- `<id>-samples.tsv`：`index` 从 0 起；`source_position` 是 replay 源文件的 1 基行号，或 LCG 该行首次取样的 0 基偏移；`arg0_bits`/`arg1_bits`、`ref0_bits`/`ref1_bits` 为无前缀的 8/16 位十六进制编码，不使用的列为空；`ref0_kind`/`ref1_kind` 为带符号的 `normal`、`subnormal`、`zero`、`inf` 或 `qnan`（安静 NaN）。**输入 SHA** 对原始位按样本行、按参数顺序小端拼接后计算，不包含元数据或参考值。
- `identity.tsv` 记录格式、MPFR 版本、512→1024→2048 位精度阶梯和三张输入表的 SHA；`SHA256SUMS` 校验发布的全部文件。相同配方、源字节与 MPFR 版本应生成相同文件；没有路径或时间戳混入身份。
- 参考值由精确输入位型出发，比较 MPFR 向下/向上两个端点按目标精度 RNE 的结果；没有唯一舍入就报错，不取近似答案。`powr` 用 MPFR 同名操作而非 `pow`；`rsqrt(-0)` 显式按 C 契约给 `-∞`。保留原工作负载中的零、次正规、溢出和域错误，不依赖被测候选过滤；NaN 只表达类别，不承诺 payload、`errno` 或异常标志。
- `header_limit` 非空且满足有限正规输入、有限参考、单输出时，额外生成 `<id>/<name>.h` 与组内 `SHA256SUMS`。若不满足则该批次生成失败；要保留非有限工作负载应留空该字段，而不是改样本。每组头独立，防止同名异组误用；`ORACLE_LIMIT` 是既有检查器的编码步距限值，不等于真实 ULP 上界。正式接入须另核查 [吞吐入口](script/throughput/build.py) 和[配对入口](script/latency/build_latency.py)的函数、长度和返回值约束。512 点可取 128/512 的前缀，不可用于独立吞吐 `--profile full` 的 1024 点；采用显式 grid 长度或从足够长的源组重新冻结。`r-r` 配对还要求被测实现实际返回有限值。

新工具的宿主测试见 [test_upstream_corpus.py](tests/host/test_upstream_corpus.py)。在单独的带日期测试工作目录运行 `python3 -B -m unittest discover -s "$RVV_BENCH/single/libmvec/tests/host" -p test_upstream_corpus.py`，其中 `RVV_BENCH` 为显式检出路径。测试包含换来源、换函数、换版本 SHA 的合成输入以及位型、分组、别名、双输出、错误和确定性检查。
