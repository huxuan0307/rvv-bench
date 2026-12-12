# libmvec 配对性能与延迟框架

[配对驱动](paired_main.c) 持有 `main()`、遍历矩阵并输出协议；[探针模板](paired_probe_impl.inc) 直接调用所选归档的 `_ZGV`。数学实现不包含测试入口。配对注册表当前登记 `latency.f32` 标记的 binary32 家族：每族注册 VLA-nomask 的 `_ZGV{L}Nxv_<fn>`（L=1/2/4/8）四格，模板为 [paired_probe_f32.inc](paired_probe_f32.inc)，实际仅能选取所用归档提供的 ABI 格。`--functions` 是必填项：构建器与 [快速迭代流水线](../script/latency/iterate_paired.py) 都不隐式选函数，必须显式点名。函数清单只由[唯一注册表](../script/function_registry.py)与 [paired_registry.h](paired_registry.h) 宏表派生，新增函数不复制探针代码。atan2 参数顺序是 `y,x`。新增注册本身不代表已在目标校准，私有 `_len` 不在此矩阵。独立的[吞吐框架](../throughput/README.md)使用 `LIBMVEC_CSV,3`；不能用其解析器读取配对协议 2。

## 工作量与依赖

- **延迟**：`B=S=1`，上一次返回值经 `r-r` 和 `seed+(r-r)` 形成真实依赖，下一次调用仍收到原始 seed 位。masked 先清理 inactive 返回 lane，atan2 则把同一个零加到两个 operand。测到的是含加载、桥接和 ABI 代价的调用链，不是纯内核延迟。
- **吞吐**：独立调用按相同 corpus 前缀和谓词运行；`B` 重复 pass，`S=1,2,4` 控制窗口内的独立 streams。`N` 是每 pass 的标量元素数，`L` 是每调用 lane 数；完整工作量是 `calls=R×K×B×(N/L)`。`N%L!=0` 或 `(N/L)%S!=0` 的点有显式 skip，不改工作量去凑结果。
- **输入**：显式指定冻结的 binary64 正规、非零输入头与 SHA256 清单；参考必须有限。各头须包含 `DATA_COUNT`、`ORACLE_LIMIT`、`input_bits`、`reference_bits`；`second_bits` 仅用于 atan2。binary32 家族用同一格式的 8 位十六进制字（`U` 后缀），种子须为有限正规数且参考有限；`r-r` 闭环要求返回有限，所以指数型家族的种子必须避开溢出（exp(x) 溢出时 `inf-inf` 会破坏桥接）。若独立吞吐工具的一元头带第二参数占位，先派生严格一元头并锁其 SHA256，保留原头、派生关系和输入/参考位型，不把占位作为第二输入。`exp` 的正输入在仅延迟模式中限为 `x ≤ 709`，在包含吞吐模式中限为 `x ≤ 687`（给正值累加留余量）；有限下溢结果可维持闭环，不代表下溢语义已验。`sin` 不限有限正规输入幅度，但慢归约数据若纳入应单列其分布，避免冒充常见输入。RNE 下只有返回有限数的 active lane 才能用 `r-r` 恢复输入；调度校准需另以 trace 核验冻结前缀返回有限、恢复位型正确。窗口结构、编码步距检查和 checksum 只用于定位计时/映射问题，不再做运行时真值 oracle 比较；真值 ULP、特殊值、完整 ABI 和消费者 LTO 由独立精度/ABI 测试负责。

## 构建

从 rvv-bench 根目录执行。下例只构建，不启动模拟器；`PAIRED_OUT` 必须是新目录，`DATA` 必须包含对应 `.h` 及清单。`ARCHIVE` 是含所选 LMUL 格的 logf 候选归档（`header/`、`common/`、`logf/` 构成的静态库），`CANDIDATE` 是同一次构建的候选标识；归档与标识都显式传入，避免误链接默认安装的 `libmvec`。

```sh
S=single/libmvec/script/latency
python3 -B "$S/build_latency.py" --protocol paired \
  --prefix "$PREFIX" --data-dir "$DATA" --header-sha-file "$DATA/SHA256SUMS" \
  --functions logf --lmuls 1,2,4,8 --cells vla-nomask --vlen 128 \
  --math-archive "$ARCHIVE" --candidate-id "$CANDIDATE" \
  --modes latency --serial 1 --output "$PAIRED_OUT" --tag paired
```

- 单格候选验证用单归档单函数：`--functions logf --lmuls 1,2,4,8 --cells vla-nomask --modes latency` 只构建四格 VLA-nomask 延迟入口（binary32 家族当前只有延迟探针）。`--only-case` 支持逗号或分号分隔多个公共探针名，同时裁剪编译、所需链接符号和运行矩阵。同一镜像要选多个函数时，所选归档必须同时提供这些函数的全部所选 `_ZGV` 入口；一个候选归档只含一个家族，换家族就用各自的归档。
- 不传 `--functions` 时构建器在参数解析期报错，不会退回到某个默认函数。默认链接安装库。`--math-archive` 只在配对模式启用，必须提供所编译的全部 `_ZGV` 符号；标量参考来自工具链的真实 `libm-2.44.a`，不经自动引入 `libmvec.a` 的 `-lm`。`--split-modes` 下 `--math-archive` 按归档入口符号逐格判定（每格一镜像的候选链），缺格时点名具体符号。显式传入 `--candidate-id` 标识候选。`--lto` 审计最终链接后的基准，不代表实际消费者的 LTO 验收。
- 构建目录含 ELF/BIN、编译命令、快照和 SHA256、链接映射、依赖审计及机器用 manifest。`--skip-audit` 只让审计失败的镜像保留下来，不能把失败改为通过；未冻结的语料和审计失败的构建只用于诊断。
- LTO 依赖自动审计只是筛查。验收须逐格检查最终 ELF：`rdcycle` 确实包围实际目标调用；延迟路径从返回寄存器经过桥接写回下次调用的 ABI 实参并跨回边，不能只有一条未被消费的同源 `vfsub`；吞吐路径的实参从独立种子加载而不是上一次调用的结果。找不到明确计时边界、返回到实参的数据流或独立种子加载，不能仅凭自动审计成功签收。

## 标量基线延迟

标量基线只需要标量 libm 的串联调用，不需要 libmvec。`scalar` 组在构建时由
`--function`/`--scalar-type`/`--seed-bits` 派生唯一探针，脚本和驱动里不写函数名；
它不引用 `_ZGV` 符号，构建器按 `vector=False` 跳过 `libmvec.a` 和
`libm-2.44.a`：

```sh
python3 -B "$S/build_latency.py" --prefix "$PREFIX" \
  --output "$SCALAR_OUT" --groups scalar --function "$FUNCTION" \
  --scalar-type float --seed-bits "$SEED_BITS" --entries "${FUNCTION}_scalar" \
  --tag scalar-baseline --k-list 0,4,8,16,32 --rounds 10 --prelude 16

python3 -B "$S/run_latency.py" --bin "$SCALAR_OUT/latency-scalar-baseline.bin" \
  --output "$RUN" --kind gsim --emu "$EMU" --reference "$REF" \
  --dramsim3-ini "$DRAM_INI" --timeout 24h

python3 -B "$S/latency_parse.py" --run "$RUN" --output-dir "$ANALYSIS"
```

`fit.csv` 的斜率是所选标量函数的串联调用 cycles/chained call；这条链使用函数
无关的 branchless 回灌（`y-y+seed`），因此可与后续向量入口同口径比较。精度不在
这里判定，由独立 accuracy 测试负责。

## 配对协议 2

紧凑计时日志按 [paired_protocol.h](paired_protocol.h) 编码：`PAIR_HEADER` 固定矩阵和计时配置，`PAIR_CASE` 在第一条 `P` 前完整映射索引、ABI、函数、`L`；`PAIR_SEED` 绑定各函数的 `N` 前缀。`count` 是加载的最大请求前缀，非整个头的 `DATA_COUNT`。窗行为：

```text
P,<index>,<l|t>,<N>,<B>,<K>,<S>,<round>,<calls>,<cycles>,<R>
```

`round=0` 为 first，1–2 为 warmup，3 起为 steady。窗口在区间外缓冲输出；`PAIR_CHECK` 可能早于同一组最后一条 `P`，当前只保留结构计数（`checks=0,failed=0`）。按键而非相邻行核对 `PAIR_SKIP`、`PAIR_WARN`、`PAIR_CHECK`，最后只允许一个 `PAIR_END`，其中 `records/checks/failed` 必须与明细一致。`K=0` 不运行计时工作；校准对照也不做数学检查。数学正确性由独立精度测试负责，不在计时运行中重复。带 `R` 的紧凑行是当前计时格式；无 `R` 的紧凑或 verbose `PAIR` 历史记录不能用作当前计时验收。

`R` 是一个 `rdcycle` 区间内的重复倍数，范围 1–64。`auto` 每点用一个不记入正式轮次的窗口估算 `R`，目标 40,000 原始周期，可能在不同点、模式或候选中选不同 `R`。这次预测不改变正式统计口径。`calls` 已包含 `R`；成本直接用 `cycles/calls`，拟合时用 `cycles/R` 和 `calls/R`，不能再多除一次。`K=0` 只作诊断；非零工作报告要求原始 steady 窗全部不少于 20,000 cycles、至少五个 steady 窗，样本 CV ≤1%；相对差的绝对值低于 0.2% 是平局，边界不算平局。

## 运行与验收

[配对运行器](../script/latency/run_paired.py)保存带时间戳的独立运行、staging、DiffTest 和进程证据；[配对解析器](../script/latency/paired_parse.py)只读这些记录，不启动目标。仅在获准启动模拟器后执行第一条命令；`RUN` 和 `ANALYSIS` 是两个新的输出目录，`RUN` 的名称含 `YYYYMMDD-HHMMSS`，两者都不能位于构建路径下。

```sh
python3 -B "$S/run_paired.py" --manifest "$PAIRED_OUT/manifest.json" \
  --kind gsim --emu "$EMU" --reference "$REF" --dramsim3-ini "$DRAM_INI" \
  --output "$RUN" --seed 123456789 --timeout 2h
python3 -B "$S/paired_parse.py" --run "$RUN" --out "$ANALYSIS"
```

- `samples.csv` 保留每轮的阶段、调用数和原始周期；`cells.csv` 按点给出稳态窗数、最小/平均周期、每调用成本、样本 CV 和质量状态。其中 `control` 为零工作诊断，`insufficient-steady`、`short-window`、`unstable` 分别为轮数、窗口和抖动不达标，只有 `eligible` 可用于拟合。
- `fit.csv` 对同一 case/mode/N/B/S 下至少两个达标的非零 K 点，用平均原始周期除以 R 对调用数除以 R 拟合，含斜率、截距和最大相对残差。`acceptance.csv` 的 `complete` 仅表示单次运行及身份完整，不表示所有点达标，更不是性能 A/B 结论。
- `paired_parse.py --manifest FILE --log FILE` 只核对 guest wire，输出 `evidence=diagnostic`，不生成计时 CSV；它不接收旧协议、trace 或不完整前缀。自动短窗预警来自未输出的预测窗；解析核对已有预警，质量仍按实际稳态窗判定。
- 正式比较需要同配置的独立运行、冻结输入、完整窗口、正确 footer、成功退出、单行 RTL Core 0 GOOD TRAP、DiffTest 参考及无错误/禁用证据。trace 镜像只用于参数位追踪，不由当前计时运行器验收；不同模拟器不做性能 A/B。

## 快速迭代流水线

[iterate_paired.py](../script/latency/iterate_paired.py)把「建镜像 → NEMU 预检 → GSIM → 汇总表」串成一条命令：每个 `(函数, 探针)` 单独建镜像并并行推进，墙钟由最慢单元决定。它不改变协议口径，只是把窗口压到刚过门限并并行化，用于实现迭代期的「这一版能不能接受」；正式证据仍用 `--profile full` 复核。

```sh
python3 -B "$S/iterate_paired.py" --prefix "$PREFIX" --data-dir "$DATA" \
  --header-sha-file "$DATA/SHA256SUMS" --emu "$EMU" --reference "$REF" \
  --dramsim3-ini "$DRAM_INI" --functions logf \
  --probes m1_scalable_unmasked --math-archive "$ARCHIVE" --candidate-id "$CANDIDATE" \
  --profile fast --output "$OUT"
```

- `--profile fast`：`K=1`、仍取 8 轮（稳态窗不少于 5 个）。`R` 交给构建器的 `--timing-repeat auto`：先用一个不计入正式轮次的预测窗按 40,000 周期目标自选 `R`，所以实现变快变慢都不用手工调参；`--profile full` 即 `K=1,2` 的正式档。
- 并发池默认 64、单镜像超时默认 24 小时，不需要为了“降噪”调小；日志打印峰值并发并写 `concurrency.tsv`。`--probes` 的可用名由注册的函数族决定：binary32 家族用 `m1`–`m8_scalable_unmasked`，`m1_auto` 只对历史 binary64 自动链有效。
- 门限：`quality=eligible`、最短窗 ≥20,000 cycles、稳态窗 ≥5、样本 CV ≤1%；任一不满足则以非零状态退出并在 `summary.csv` 的 `gate` 列写明原因。
- `summary.csv` 每行一个 `(函数, 探针, K)`：`mean_cycles_per_call` 单次调用平均周期、`min_window_cycles` 最短窗、`sample_cv`、`quality`、`gate`。

历史闭环延迟（`LAT_*`）见[历史延迟与扩展方法](INTEGRATION.zh.md)。
