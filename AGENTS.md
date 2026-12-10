# 测试运行目录约束

用户于2026-11-14明确要求：

- 不允许在任何 `build` 路径下运行测试，构建产物目录不作为测试运行目录。
- 每个测试运行目录名称必须包含日期和时间，例如 `20261114-014236-sevenmath-gsim`。
- 测试工作目录、输出、staging、日志和模拟器临时输出必须使用独立的带日期时间运行目录，不写入 build 路径。
- 将重要源码快照及 bin/elf 归档到对应任务目录，保存校验清单。
- 已停止的测试不得自动恢复；重新运行必须依据最新用户授权及上述目录规则。

## 测试快速迭代方案

延迟、吞吐、精度三类测试的快速迭代方案（快档命令、实测墙钟、误差与正式档边界）见 [single/libmvec/FAST-ITERATION.zh.md](single/libmvec/FAST-ITERATION.zh.md)。快档只用于判断「这一版是否退化」，交付与 G4/G5 数值必须用 full 档独立运行，并在证据中登记档位与身份。

## glibc 语料生成与消费流程

本仓库用 `single/libmvec/script/generate_upstream_corpus.py` 把显式锁定的 glibc 上游输入冻结成离线 f32/f64 语料。生成器不联网、只读输入、拒绝覆盖已有输出；**生成语料不等于精度验收，也不表示对应 RVV 入口已经注册或实测**。完整输入契约和输出字段见 [single/libmvec/UPSTREAM-CORPUS.zh.md](single/libmvec/UPSTREAM-CORPUS.zh.md)。

### 生成

配方包由 `recipes.tsv`、`sources.tsv`、`meta.tsv` 三个文件组成；`sources.tsv` 必须登记 glibc 相对路径、完整源码 revision 和文件 sha256。调用方提供 glibc 源树、配方包和新输出目录，输出目录的父目录须已存在：

```sh
GLIBC=/absolute/path/to/locked-glibc
LOCK=/absolute/path/to/recipe-bundle
OUT=/absolute/path/to/new-upstream-corpus
python3 -B single/libmvec/script/generate_upstream_corpus.py \
  --glibc-root "$GLIBC" --recipes "$LOCK/recipes.tsv" --output "$OUT"
(cd "$OUT" && sha256sum -c SHA256SUMS)
```

输出包含 `identity.tsv`（格式、MPFR 版本、512→1024→2048 位精度阶梯和输入表 sha）、`groups.tsv`、`abi-coverage.tsv`、每组 `<id>-samples.tsv`、`SHA256SUMS`，以及满足 `header_limit` 条件时的 `<id>/<name>.h`。相同 glibc 文件字节、配方和 MPFR 版本应生成相同文件；路径和时间戳不得进入身份。

### 消费

- **性能入口（已走通）**：把生成头按 `--data-dir` 所需的 `<function>.h` 布局放进性能数据目录，交给 `iterate_throughput.py` 或 `latency/iterate_paired.py`；配对延迟需要时还可提供 `--header-sha-file`。这条路径不改注册表。
- **精度入口（需显式登记）**：`rounding_accuracy.py` 读取注册表中的 `fixture.header`、`count`、`count_macro`、`x_array`、`ref_array`、`sha256`，以及可选的 `manifest`、`semantics`；生成器的 `<id>/<name>.h` 不会自动成为这些 fixture。接入新语料必须在专门提交中登记真实 count/sha、兼容头和 manifest/semantics，再跑 NEMU + MPFR cell gate。若只为一次性验证做临时兼容，必须在任务记录中说明并在验证后恢复，不能提交这种临时改动。
- 生成器输出的 glibc `replay` 语料只覆盖源文件中的输入点（当前 cosf/logf 为 normal 值）；零、次正规、inf、NaN、flags/errno 等特殊语义仍由单独的 semantics/directed 检查覆盖，不能把“replay 全过”说成“所有特殊值全过”。
- 当前端到端（全量精度或性能）验证范围仍只覆盖 `cosf`、`logf` 的 **`glibc` 来源变体**，f32 4096 点，LMUL 1/2/4/8；`algo-migration` 中 `cosf` 另外 8 个、`logf` 另外 10 个来源已完成“构建 + NEMU 全量 4096 点运行”流程验证，但没有全量精度门限或性能数据。其它来源、其它函数或 f64 要走同一条构建/测量流程重新验证，不能仅凭生成器支持就宣称已验收。

### 再生成策略

语料生成是确定性的，**不需要每次测试都重新生成**。先固定 glibc revision、配方包和 MPFR 版本，生成一次并校验 `SHA256SUMS`，后续延迟/吞吐/精度运行直接复用。只有 glibc 源字节、配方、MPFR 版本或生成器语义发生变化时才重新生成；重新生成后必须重新核对 `identity.tsv` 和 `SHA256SUMS`，并把长期使用的语料归档到任务的 `data/`。
