# 延迟、吞吐与精度的快速迭代方案

状态：当前（2026-11-22）。适用于 libmvec 新函数/新实现的功能与性能迭代；正式证据仍以各协议的 full 档为准。

一句话：**快档只回答「这一版比上一版退化了吗」；正式数值一律用 full 档独立运行**。三类测试都用"小样本/快档先跑通 → 判退化 → 再请正式档"的顺序，避免在仿真器启动开销上反复烧时间。

## 0. 通用原则

- 快档与正式档共用同一协议、窗口门限和统计口径，差别只在成本与精度；**不得跨档混算、平均或拼接**。
- 每类跑完都自带门限（窗口≥20,000 原始周期、稳态窗数达标、CV≤1%、质量和状态均为 passed），由脚本判定并非零退出；**不要手工改 CSV 或拼窗口**，按提示放大 R、缩规模或换 full。
- 快档结果只能出现在迭代记录里；交付、G4 结论、G5 报告中的数字必须来自 full 档独立运行，并登记档位、R、镜像、工具链/仿真器身份。
- 墙钟下限主要由仿真器启动决定（SoC 启动约 64–70 万访客周期、gsim 约 1,000–1,400 周期/秒），单镜像下限约 8–11 分钟；与窗口长度关系不大。并发越多单镜像越慢。

## 1. 延迟（配对调用链，`script/latency/iterate_paired.py`）

正式协议：每行一个 `(函数, 探针, K)`，延迟为 K 次串联调用的斜率（cycles/call），包含真实 ABI 调用链；手写链与编译器自动向量化链（`m1_auto`）分开登记。

```sh
S=<rvv-bench>/single/libmvec/script; DATA=冻结输入目录; OUT=带日期时间的新目录
python3 -B "$S/latency/iterate_paired.py" --prefix "$PREFIX" --data-dir "$DATA" \
  --header-sha-file "$DATA/SHA256SUMS" --emu "$EMU" --reference "$REF" \
  --functions sin,exp \
  --probes m1_scalable_unmasked,m1_auto --profile fast --jobs 4 \
  --output "$OUT" --pair-check --timeout 2h
```

- 快档：`K=1`、8 轮（稳态窗≥5），`R` 由构建器 `--timing-repeat auto` 按 40,000 周期目标自选，实现变快变慢都不用调参；4 单元并行实测约 **6–7 分钟**。
- 与正式档（`--profile full`，`K=1,2`）误差：手写链 ≤0.03%；自动向量化链 ≤1%（同 R、同窗口两轮实测约 0.8% 波动）。
- `--pair-check` 打印自动链与手写链的差，用于确认两套调用路径仍然一致。
- 输出：`summary.csv`，每行 `mean_cycles_per_call`、`min_window_cycles`、`sample_cv`、`quality`、`gate`。
- 正式档：同命令去掉 `--profile fast`（默认 full）或显式 `--profile full`，独立运行、独立登记。
- 标量基线：`build_latency.py --groups scalar --function <fn> --scalar-type float --seed-bits <bits>` 构建无 `_ZGV` 的纯标量镜像，`run_latency.py` 用 gsim 运行，`latency_parse.py` 拟合 `cycles/chained call`；不需要 libmvec，也不做运行时数学检查。

### 1.1 binary32 家族（f32，`_ZGV{L}Nxv_<fn>`）

f32 家族走同一套 paired 协议，差别只在被登记的格子与 N：

```sh
S=<rvv-bench>/single/libmvec/script; DATA=冻结输入目录; OUT=带日期时间的新目录
python3 -B "$S/latency/iterate_paired.py" --prefix "$PREFIX" --data-dir "$DATA" \
  --header-sha-file "$DATA/SHA256SUMS" --emu "$EMU" --reference "$REF" \
  --functions <fn> \
  --probes m1_scalable_unmasked,m2_scalable_unmasked,m4_scalable_unmasked,m8_scalable_unmasked \
  --profile fast --lengths 512 --jobs 4 \
  --math-archive <四格候选归档> --candidate-id <候选标识> \
  --output "$OUT" --timeout 24h
```

- 只登记 VLA-nomask 四格（m1/m2/m4/m8）：binary32 家族的冻结 ABI 与候选归档只有 `_ZGV{L}Nxv_<fn>`
  （fixed 仅 m1/m2、没有 masked 入口），其它格建不出镜像。要一次看清四格入口，
  用构建器自带的选择器：`build_latency.py … --protocol paired --functions <fn> --lmuls 1,2,4,8 --cells vla-nomask`。
- `--lengths` 不能沿用 f64 的 128：SEW=32 时 m8 是 32 lane，N=128 只有 4 calls/趟，
  `--timing-repeat` 撞 64 上限、窗口到不了 20,000 周期（`PAIR_WARN window_too_short`）。
  512 是四格都能自动定 R 的取值（m1 R=2 … m8 R=6）。
- 实测快档：四格并行 **5 分 50 秒**（建镜像 2 秒 + NEMU 预检 <1 秒 + GSIM 338 秒 + 解析 1 秒），
  周期/调用 m1 163.34 / m2 177.18 / m4 283.80 / m8 405.63，CV ≤0.1%，门限全 ok。

## 2. 吞吐（库态 A/B，`script/throughput/iterate_throughput.py`）

正式协议：每个 `(函数, 模式)` 单独建镜像 → NEMU 预检 → 分片 GSIM → 汇总；十轮中前 3 轮预热、后 7 轮 steady，周期/元素 = 稳态 S 轮平均窗口周期 ÷ R ÷ (N·K)（S=7，即 sum(稳态窗 cycle) ÷ S ÷ R ÷ (N·K)）。

```sh
python3 -B "$S/throughput/iterate_throughput.py" --prefix "$PREFIX" --data-dir "$DATA" \
  --case sin,exp --emu "$EMU" --reference "$REF" \
  --profile fast --jobs 10 --output "$OUT" --pair-check --timeout 24h
```

- 快档（默认）：每个模式单独镜像，`R` 按「30,000 ÷ (N·K·预期周期/元素)」逐模式推算（标量 R=3–26、向量 R=4–14），窗口不足可 `--retry-short-window` 自动放大重跑；`--r-cache` 把本轮实测周期/元素回写，下次直接命中。
- 实测：20 镜像并行约 **20 分钟**；与正式档（`--profile full`，`R=32`）误差 ≤0.32%（最大 `exp` auto_m8，多数 ≤0.13%）。
- 门限：7 个 steady 窗、每窗≥20,000 原始周期、CV≤1%、运行与测量状态均 passed。
- `--pair-check` 打印自动向量化（auto_mN）相对直接调用（direct_mN）的差。

### 2.1 每格一镜像：候选归档 + 单格 split

候选源码（coder 的 worktree）和安装版 `libmvec.a` 不是同一份实现，所以「一格一次测量」必须
用候选自己的归档。两步：

```sh
# ① 候选归档：一函数一格一个入口 TU，符号校验 + 快照 + manifest
python3 -B "$M/build_candidate_archive.py" --gcc "$GCC" \
  --source <候选 algo-migration 目录> --variant glibc --functions <fn> --lmuls 1,2,4,8 \
  --output "$ARCHIVE_OUT"
# 打印 ARCHIVE=<路径> 与 SHA256=<值>；失败打印 ARCHIVE_REJECTED <原因> 并返回非零

# ② 单格镜像：只链接候选归档，镜像里只允许出现本格符号
python3 -B "$S/throughput/build.py" --prefix "$PREFIX" --output "$BUILD" --data-dir "$DATA" \
  --case <fn> --profile grid --lengths 128 --batches 1 --timing-repeat 6 --lto \
  --direct-interface nx --split-modes --modes direct_m4 \
  --math-archive "$ARCHIVE_OUT/libmvec-glibc.a"
```

- 入口布局只有函数优先一种：`<fn>/<variant>-<fn>_m<L>.c` 必须自包含；每条格文件只 include
  `../header/<variant>.h`。`header/<variant>.h` 与 `common/<variant>/*.c` 随快照复制，
  `common/<variant>/*.c`（纯常量表单元）自动编成 support 对象并排在归档最前，不需要
  `--support`；缺格文件时构建器直接拒绝并点名，不回退到任何旧目录。
- 符号契约：请求格必须有且只有一个已定义的 `_ZGV{L}Nxv_<fn>`（`FUNC GLOBAL` 且带
  `[VARIANT_CC]`）；归档里出现**未请求** LMUL 的 `_ZGV{L}Nxv_<fn>` 直接拒收（防错格）；
  同 TU 额外导出的 fixed/masked 入口与内部符号只记录、不报错。
- 编译选项：`-O2 -march=rva23u64 -mabi=lp64d -mcmodel=medany -mrvv-vector-bits=scalable
  -mrvv-max-lmul=m<L> -frounding-math -ftrapping-math -fno-math-errno -fno-common -Wall`。
  `-mcmodel=medany` 是链接进裸机镜像（`-nostdlib -no-pie`，代码在 0x80000000）必需的，
  少了会在 `R_RISCV_HI20` 上 relocation 溢出。变体需要额外宏用 `--define K=V`（可重复）。
- `--math-archive` 与 `--split-modes` 一起用时按归档的入口符号逐格判定：任何 `--case` 都可尝试，缺格时点名 `_ZGV{L}Nx{v,vv}_<fn>`，没有函数名白名单。
- `iterate_throughput.py` 接受同一组 `--math-archive`，并把候选归档 sha 写进 `run.csv`。

### 2.2 每次 GSIM 之前的 NEMU 预检（调度依据）

`iterate_throughput.py --precheck nemu`（默认）会用 `--nemu <解释器>` 真跑一遍最终镜像，
从它的统计行读 `total guest instructions = N`，然后打印并落盘：

- `I/2000` 秒 = 按 GSIM 每秒约 2,000 周期折算的测量部分；
- SoC 启动余量 700,000 周期 ≈ 350 秒（启动与 lmul 无关，是单镜像的固定底噪）；
- 估算 GSIM 秒数 = `(guest 指令 + 700,000) ÷ 2,000`，写进 `precheck.csv`、
  `summary.csv`（`guest_instructions`/`est_gsim_seconds`/`gsim_wall_seconds`）与 `run.csv`。

`--precheck-budget`（默认 1e9 指令）在启动任何 GSIM 之前把整轮意图挡掉；
`--max-gsim-estimate`（默认 1800 秒，0 关闭）挡掉单个超长镜像。
- 估算是**上界近似**：实测 f32 单格 N=128 R=6 的镜像 NEMU 报 1.33–1.58M 指令、
  估算 1017–1139 秒，而实际 GSIM 墙钟只有 514–591 秒（约 0.52 倍）——公式把 guest
  指令直接当周期，实际 IPC≈1.4。用它判量级和排序可靠，不要当测量值。

## 3. 精度（真值 ULP 与语义，`script/accuracy/`）

两个层次别混：**G2 的档位是候选筛选标准，G3 的预算是最终交付接口契约**；两者用同一真值 ULP 定义，但候选档不能替代最终档。完整口径见 [accuracy-screening.md](../workflow/docs/accuracy-screening.md)。

快速迭代按"先构建、再小样本采集、最后主机判档"推进：

1. **物化共享头**（主机，秒级）：`gate.py prepare --oracle-dir <压缩oracle> --headers-dir <共享头目录>`。
2. **构建验证**：`gate.py run --build-only ...` 只验证交叉编译与链接，不跑目标（快）。
3. **小样本目标采集**（NEMU，最贵的环节）：`rounding_accuracy.py run --samples N --max-instr CAP ...`。`--samples N` 每函数、每入口范围抽取 N 条冻结语料；`CAP` 是该次所有镜像共享的 guest 指令上限。**本轮总预算 1,000,000,000 条 guest 指令是整轮共享的，不是每镜像额度**；先用两个小量点实测指令数与 NEMU 墙钟，再拟合出批量规模。
4. **完整性核验**：`rounding_accuracy.py analyze ...` 核对原始执行记录、`GOOD TRAP`、`0 < guest_instructions < max_instr`，输出 `lanes.csv.gz` 与 `COMPLETE.csv`。
5. **主机 MPFR 判档**（采集之后，分钟级）：`mpfr_accuracy.py analyze --profile unit --samples N --max-ulp 1` 与 `--max-ulp 3.5` **用同一份采集各判一次**，不重跑目标；同时给 `精确 oracle`、函数/接口/LMUL、`--capture-complete`。每个样本独立判 pass/fail/unresolved，必需样本缺失或未决不能签收该档。
6. **标量基线采集**（无 libmvec）：`scalar_capture.py --cc <gcc> --header <冻结头>/expf.h --function expf --output <运行目录> --nemu <nemu>` 直接调用标量 libm，默认只采集 RNE（round-to-nearest, ties-to-even）并写出九列 `lanes.csv`；随后用 `max_ulp.py <lanes.csv> --oracle-dir <冻结头目录> --profile perf --functions expf --scalar --frm RNE` 判独立 MPFR 最大 ULP。`--all-frms` 仅保留为历史诊断入口，S1 不使用。该入口只采标量观测，不做运行时参考位比较。
7. **行为快查**（不判真值）：`frm_observe.py run` / `compare` 观察五种 frm 下的输出位型、返回 frm/fflags/errno 与粘滞位；`rounding_group_compare.py` 只描述两组差异，不判对错。

- 快档边界：小 `--samples` + 小 `--max-instr` 只用于"路径通不通、采集与判档链路是否可用"；任何 `PASS` 分类、非 RNE 的历史分箱、build-only 或主机测试都不是数值通过；数值通过只认 RNE-only 的严格 ULP 上界。
- 正式档：全冻结 corpus、全样本、最终安装库与消费者 LTO off/on 各自判定；G3 用最终产物重做，G5 由审阅人用原始位型与冻结 oracle 复算。

## 4. 迭代节奏（建议流程）

1. 先跑**最小可证伪样本**：构建/链接、NEMU 预检、小 samples，确认路径、身份和采集完整性。
2. 再跑对应**快档**判断退化：延迟约 6–7 分钟、吞吐约 20 分钟、精度按小样本批次。
3. 快档显示无退化后，才申请**正式档**：延迟/吞吐 full 档独立运行，精度全 corpus 采集 + 主机判档。
4. 每轮审核计轮：同轮返工不计轮，只有定案的有效轮才在审核账 `+1`；轮数上限取冻结索引。
5. 门限不达标时按脚本提示放大 R / 缩小规模 / 改 full 档重跑；**不手工改 CSV、不拼窗口、不跨档平均**。

## 5. 成本速查

| 测试 | 快档命令 | 实测墙钟 | 与正式档误差 | 正式档 |
|---|---|---|---|---|
| 延迟 | `iterate_paired.py --profile fast`（4 单元并行） | 6–7 分钟 | 手写链 ≤0.03%，自动链 ≤1%（约 0.8% 波动） | `--profile full`（K=1,2） |
| 吞吐 | `iterate_throughput.py --profile fast`（20 镜像并行） | 约 20 分钟 | ≤0.32%（多数 ≤0.13%） | `--profile full`（R=32） |
| 吞吐（单格一镜像） | `--split-modes --modes direct_mN --math-archive …`（4 格并行） | 9.5 分钟（GSIM 514–591 秒/格，NEMU 预检 0.1 秒/格） | 与多模式镜像同一口径（7 稳态窗、CV≤1%） | 同上 |
| 精度 | `gate.py prepare/--build-only`、小 samples 采集 + 主机 MPFR | 由 guest 指令数决定（先小样本标定） | 真值 ULP 判定本身无档位误差，只有样本/覆盖差异 | 全 corpus + 全样本 + 最终安装库 |

## 6. 身份与证据

- 一次运行内保持同一身份：镜像、构建前缀、仿真器/参考模型、DRAM 配置、冻结输入；跨仿真器不做性能 A/B。
- 快档只写迭代记录（`rounds/` 或迭代目录），正式档数字进 G4/G5 证据；档位、R、镜像、身份登记到 [证据 schema](../workflow/docs/evidence-schema.md)。
- 档位变化（阈值、模式矩阵、计时口径）属于合同变更，须 G0 重新批准，不能当作"再迭代一轮"。

相关文档：[延迟框架](../latency/README.zh.md)、[吞吐协议](../throughput/README.md)、[精度筛选](../workflow/docs/accuracy-screening.md)、[G4 档位与自动选参](../workflow/docs/operation.md#g4-快速迭代档测量档位与自动选参)。
