# 函数注册表

`functions.json` 是 libmvec 基准里函数能力的**唯一事实源**。脚本与主机测试按
“能力/角色”选取函数，不在源码里写函数名字面量；新增或迁移一个函数只需要改
这一份数据（以及它指向的 C 侧语料/探针表）。

```text
registry/functions.json   数据（唯一事实源）
script/function_registry.py  加载、导入期校验、派生常量
```

## 消费者

| 模块 | 用途 |
| --- | --- |
| `script/throughput/build.py` | 构建族、二元函数、仅归档函数、编译器 ABI 族、入口符号、快照身份 |
| `script/runner_common.py`、`script/throughput/compact_csv.py` | 14 个吞吐函数的集合 |
| `script/latency/build_latency.py`、`iterate_paired.py` | 配对协议族与 binary32 族 |
| `script/accuracy/gate.py`、`mpfr_accuracy.py`、`rounding_accuracy.py` | 精度语料、门禁夹具、语义/状态模型、真值函数 |
| `script/accuracy/frm_observe.py`、`rounding_group_compare.py` | SEW 宽度 |
| `script/migration/build_candidate_archive.py` | 候选归档的函数优先布局、依赖快照与符号门禁 |
| `tests/host/` 全部相关用例 | 角色（`registry.role(...)`）派生被测算子与期望符号 |

## 顶层字段

| 字段 | 说明 |
| --- | --- |
| `schema` | 数据版本，当前为 `1`；加载器按此版本校验 |
| `order` | 函数的权威顺序（构建/性能遍历顺序），必须覆盖且只覆盖 `functions[]` 中的名字 |
| `gate_order` | 精度门禁的执行顺序，必须是 `order` 的子集；列出的函数必须有 `gate` 记录，有 `gate` 记录的函数必须列出 |
| `roles` | 固定角色到函数名的映射，见下表 |
| `functions` | 函数记录数组，`name` 唯一 |

## 函数记录

| 字段 | 说明 |
| --- | --- |
| `name` | 函数名，同时是入口符号后缀 |
| `sew` | 32 或 64；精度语料按此选择 32/64 位字宽与状态模型 |
| `lmuls` | 精度格支持且严格递增的 LMUL 列表（`entry_symbol` 按此拼 `_ZGV{L}Nx{v,vv}_<fn>`） |
| `build.perf` | 是否属于 14 个吞吐构建族（`--case` 可选项） |
| `build.binary` | 是否二元函数（入口用 `vv` 修饰、输入头有 `second_bits`）；必须与 `gate.binary` 一致 |
| `build.new_only` | 是否只存在于显式替换归档（安装库没有） |
| `build.gcc_abi` | 安装编译器的数学表是否已有该入口（决定 `auto_*` 模式口径） |
| `latency.paired` | 是否登记配对（延迟+吞吐）协议 |
| `latency.f32` | 是否属于 binary32 配对族（四格 VLA-nomask） |
| `latency.latency_only` | 是否只登记延迟探针、不登记吞吐孪生 |
| `latency.auto` | 是否有自动向量化探针 |
| `accuracy.cell` | 是否有 f32 单格精度语料与 `cell` 记录 |
| `accuracy.legacy` | 是否列入旧精度链（binary64 的 sin/cos/log/exp/pow） |
| `accuracy.extra` | 是否列入附加精度链（binary64 的 atan/acos/log10/atan2） |
| `accuracy.fixture` | 仓库内固定精度语料身份：`fixture{header,count,limit,sha256}`；外部生成语料可省略，此时不固定 SHA |
| `accuracy.arrays` | 与 `fixture` 配套的数组名：`{input,second,reference}`，一元函数的 `second` 为 null |
| `cell` | 单格语料记录：`fixture{header,count,limit,sha256}`、`count_macro`、`x_array`、`ref_array`、`manifest`、`semantics`、`hard_gate`、`state_model`（`cos`/`exp`/`log`）、`semantic_model`（`default`/`exp`）、`truth`（真值函数名） |
| `gate` | 门禁夹具记录：`fixture{header,count,limit,sha256}`、`count_macro`、`limit_macro`、`kind`（1–6）、`single`、`binary`、`semantic_unit`、`semantic_section`、`semantic_pairs`（冻结语义样本条数）、`group`、`array_case`、`nx_case`、`log_input`、`cos_case`、`oracle_x`、`oracle_ref`、`physical_unit` |

## 角色

| 角色 | 当前指向 | 含义 |
| --- | --- | --- |
| `cell_baseline` | cosf | 单格精度基线：manifest/语义头默认取它 |
| `cell_directed` | expf | 带硬门禁的定向单格族 |
| `cell_peer` | logf | 与基线并列的第二个单格族 |
| `candidate` | cosf | 候选归档/单模式链默认函数 |
| `candidate_alt` | expf | 候选链的第二个 f32 家族 |
| `paired` | cosf | 配对协议默认函数 |
| `paired_peer` | logf | 配对协议的并列函数 |

角色只用于让测试与脚本表达“哪个函数扮演什么角色”，不改变能力；加载器会校验
角色指向的函数确实具备对应能力（cell 角色必须有 `accuracy.cell`，paired 角色必须
有 `latency.paired`），且 `cell_baseline` 与 `cell_directed` 不同。

## 导入期校验（不变量）

加载 `function_registry.py` 时即校验，任何不一致都直接失败而不是静默改门禁：

- `order` 与函数集合一一对应；`gate_order` 与 `gate` 记录互相覆盖；
- `sew ∈ {32,64}`，`lmuls` 严格递增；
- fixture 的 `sha256` 为 64 位小写十六进制；
- `build.binary == gate.binary`；`accuracy.cell` 为真时必须有合法的 `cell`；
- `accuracy.legacy` / `accuracy.extra` 为真时不能同时设 `accuracy.cell`；有
  `accuracy.fixture` 时必须有配套的 `accuracy.arrays`，没有 `fixture` 时表示语料由
  调用者显式提供、仓库不固定其 SHA；
- 角色必须指向已注册函数并满足能力要求。

## 新增一个函数

1. 在 `functions[]` 加记录，并把名字放进 `order` 的正确位置（有门禁的再放进
   `gate_order`）。
2. 若参与配对协议，在 `latency/paired_registry.h` 的宏表登记探针（C 侧只认
   `_ZGV{L}Nxv_<fn>` / `_ZGV{L}Nxvv_<fn>`）。
3. 若有仓库内固定的精度语料/门禁，准备对应头文件与清单，把长度、限值与 SHA256
   写进 `cell`、`gate` 或 `accuracy.fixture`，并在 `accuracy.arrays` 写明数组名；
   外部生成的 glibc/SLEEF 回放语料可以省略 `accuracy.fixture`。SHA256 必须来自
   复核过的夹具，不能由测试自己算出来当真值。
4. 主机测试用角色或能力派生期望值（见 `tests/host/test_cell_accuracy.py` 等），
   不新增函数名字面量；新增测试要覆盖“换函数名仍可运行”的参数化路径。
5. 跑相关主机测试与 `python3 -m py_compile`（含 `build.py --help`）。

## 快照身份

`build.py` 把本目录的 `functions.json` 复制进构建快照；`manifest.json` 的
`files` 表因此能证明一次测量对应的函数集合与语料身份。
