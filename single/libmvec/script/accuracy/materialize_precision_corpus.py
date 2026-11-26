#!/usr/bin/env python3
"""Materialize a frozen f32 accuracy corpus header from a reviewed source corpus.

用途
----
把一份**已冻结、有 SHA 记录**的二进制 f32 语料（12 字节小端头 + 若干条
``(x_bits, y_bits, reference_bits)`` 三字记录）转换成精度工具的专用 fixture 头：

* ``<fn>-accuracy-corpus.h``      C 头：``input_bits[]`` 与 ``reference_bits[]``
* ``<fn>-accuracy-manifest.csv``  逐点分类：段、活跃标记、f32 kind、参考位型
* ``<fn>-semantics.h``            特殊值语义表（每项一个输入广播到所有 lane）
* ``SHA256SUMS`` / ``README.md``  语料自身的身份与覆盖说明

设计约束
--------
1. **确定性**：除固定种子的 LCG 外没有任何随机源；同一输入 → 同一字节输出。
2. **可复核**：每个点的真值由 MPFR（默认 1024 bit）从该点的精确 f32 位型重算，
   与来源语料自带的 ``reference_bits`` 无关；``reference_bits`` 只作为编码链
   交叉校验（``ref_agrees=1`` 表示两个有向端点舍入到同一 f32）。
3. **不冒充真值**：``reference_bits`` 永远不是判定真值；判定由
   ``mpfr_accuracy.py --cell-gate`` 用 RNDD/RNDU 区间重算。
4. **覆盖**：段划分固定，README 逐段说明这一段考什么。

最小命令
--------
    python3 materialize_precision_corpus.py --function cosf \
        --source /path/to/cosf.bin --outdir /path/to/corpus

只写 ``--outdir`` 下的上述文件；不修改来源，不联网。
"""
import argparse
import csv
import hashlib
from fractions import Fraction
import math
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mpfr_accuracy as m  # noqa: E402  (同目录的真值/格式定义)

SEGMENT_LAYOUT = (
    ("source-stride", 4096, "从来源语料等步长抽取，保留真实输入分布"),
    ("binade-sweep", 1024, "跨 2^-149..2^127 每个 binade 覆盖，压大参数规约"),
    ("near-half-pi", 1024, "k*pi/2 附近的点，压灾难性相消与小结果"),
    ("tiny-angle", 512, "极小角，cos(x) 接近 1，压小角路径"),
    ("special-inactive", 512, "±0/±Inf/qNaN/sNaN/最大最小有限值，判特殊值语义"),
    ("random-bits", 1024, "固定种子 LCG 覆盖整个有限 f32 位空间"),
)
SPECIALS = (
    (0x00000000, "pos-zero"),
    (0x80000000, "neg-zero"),
    (0x7F800000, "pos-inf"),
    (0xFF800000, "neg-inf"),
    (0x7FC00000, "qnan"),
    (0xFFC00001, "qnan-negative-payload"),
    (0x7F800001, "snan"),
    (0xFFA00001, "snan-negative-payload"),
    (0x7F7FFFFF, "max-finite"),
    (0x00000001, "min-subnormal"),
    (0x807FFFFF, "max-subnormal-negative"),
    (0x00800000, "min-normal"),
)
# 语义表：一条输入广播到所有 lane 时按这个顺序取。
SEMANTICS = (
    (0x00000000, "pos-zero"), (0x80000000, "neg-zero"),
    (0x7F800000, "pos-inf"), (0xFF800000, "neg-inf"),
    (0x7FC00000, "qnan"), (0xFFC00001, "qnan"),
    (0x7F800001, "snan"), (0xFFA00001, "snan"),
    (0x7F7FFFFF, "max-finite"), (0x00000001, "min-subnormal"),
    (0x3FC90FDB, "near-half-pi"), (0xBFC90FDB, "near-half-pi-negative"),
    (0x40490FDB, "near-pi"), (0x4B000000, "2^23"),
)


def f32(value):
    """Round a Python float (f64) to f32 bits, ties to even."""
    return m.round_rne_bits(Fraction(value), m.B32)


def f32_bits_to_float(bits):
    return struct.unpack("<f", struct.pack("<I", bits))[0]


def read_source(path, function):
    """Read the frozen binary corpus: 12-byte LE header + u32 triples."""
    data = Path(path).read_bytes()
    if len(data) < 12:
        raise ValueError("source corpus is shorter than its 12-byte header")
    count, second, _third = struct.unpack("<III", data[:12])
    body = data[12:]
    if len(body) != count * 12:
        raise ValueError(f"source corpus body is {len(body)} bytes, expected {count * 12}")
    rows = [struct.unpack_from("<III", body, 12 * i) for i in range(count)]
    return data, count, second, rows


def lcg_stream(seed, count):
    """Deterministic 64-bit LCG; the state is the only mutable piece of state."""
    state = seed & ((1 << 64) - 1)

    def step():
        nonlocal state
        state = (state * 6364136223846793005 + 1442695040888963407) & ((1 << 64) - 1)
        return state >> 11

    for _ in range(count):
        word = step()
        # Keep the exponent inside the finite normal range so the segment stays
        # numerically judgeable; mantissa is free.
        exponent = 1 + (word % 254)
        mantissa = (word >> 8) & 0x7FFFFF
        sign = (word >> 40) & 1
        yield (sign << 31) | (exponent << 23) | mantissa


def build_points(function, source_bits, total_segments):
    points = []  # (x_bits, segment, source_text)
    source_count = len(source_bits)
    stride = total_segments["source-stride"]
    for i in range(stride):
        index = i * source_count // stride
        points.append((source_bits[index], "source-stride", f"source[{index}]"))
    sweep = total_segments["binade-sweep"]
    for i in range(sweep):
        # 277 binades of f32 normals (e = -126..127) plus the subnormal tail.
        exponent = -126 + (i * 254 // sweep)
        mantissa = ((i * 0x9E3779B1) >> 7) & 0x7FFFFF
        if i % 4 == 0:
            bits = (exponent + 127) << 23 | mantissa  # |x| in [2^e, 2^(e+1))
        elif i % 4 == 1:
            bits = (exponent + 127) << 23 | (0x7FFFFF - mantissa)
        elif i % 4 == 2:
            bits = 0x80000000 | ((exponent + 127) << 23 | mantissa)
        else:
            # Subnormal tail of the same sweep: 2^-149 * odd mantissa.
            bits = 0x80000000 | (1 + (i * 7919) % 0x7FFFFF) | ((exponent < -120) << 23)
            bits = (1 + (i * 7919) % 0x7FFFFF) | (0x80000000 if i & 1 else 0)
        points.append((bits, "binade-sweep", f"binade[{i}]"))
    half_pi = total_segments["near-half-pi"]
    for i in range(half_pi):
        k = 1 + i % 1024
        # delta spreads the residual so |cos| lands in many binades while x
        # stays within ~2^-8 of k*pi/2.
        delta = (i // 1024 + 1) * 2.0 ** (-8 - (i % 16))
        value = k * (math.pi / 2.0) + delta
        if value > 3.0e38:
            value = math.fmod(value, 6.0e37)
        points.append((f32(value), "near-half-pi", f"half-pi[k={k}]"))
    tiny = total_segments["tiny-angle"]
    for i in range(tiny):
        exponent = -149 + (i * 130 // tiny)  # 2^-149 .. 2^-20
        mantissa = (i * 2654435761) & 0x7FFFFF
        if exponent < -126:
            bits = 1 + (i * 104729) % 0x7FFFFF  # subnormal
        else:
            bits = ((exponent + 127) << 23) | mantissa
        if i & 1:
            bits |= 0x80000000
        points.append((bits, "tiny-angle", f"tiny[{i}]"))
    special = total_segments["special-inactive"]
    for i in range(special):
        bits, name = SPECIALS[i % len(SPECIALS)]
        points.append((bits, "special-inactive", f"special[{name}]"))
    random_count = total_segments["random-bits"]
    for i, bits in enumerate(lcg_stream(0x5EED_1234_ABCD_0001, random_count)):
        points.append((bits, "random-bits", f"random[{i}]"))
    expected = sum(count for _, count, _ in SEGMENT_LAYOUT)
    if len(points) != expected:
        raise AssertionError(f"segment layout produced {len(points)} points, expected {expected}")
    return points


def reference_bits(mpfr, function, x_bits):
    """MPFR RNE reference for the encoding-step cross-check (never the truth)."""
    fmt = m.B32
    kind = m.ieee_kind(x_bits, fmt)
    if kind in ("nan", "inf"):
        return 0x7FC00000, 0
    bounds, signs, status = mpfr.bounds(function, x_bits, None, fmt, 1024)
    if status != "ok":
        raise ValueError(f"MPFR could not enclose {function}(0x{x_bits:08x}): {status}")
    lo, hi = bounds
    left = m.round_rne_bits(lo, fmt)
    right = m.round_rne_bits(hi, fmt)
    agrees = int(left == right)
    mid = (lo + hi) / 2
    return m.round_rne_bits(mid, fmt), agrees


def render_header(function, points, references):
    macro = m.CELL_CORPUS[function][0].split("-")[0].upper() + "_ACCURACY_COUNT"
    lines = [f"/* Frozen f32 accuracy corpus for {function}.",
             " * Generated by script/accuracy/materialize_precision_corpus.py;",
             " * every reference bit pattern comes from MPFR 1024-bit RNE of the exact",
             " * input. Do not hand edit: regenerate and re-freeze with SHA256SUMS.",
             " */",
             "#ifndef %s" % macro.replace("_COUNT", "_CORPUS_H"),
             "#define %s" % macro.replace("_COUNT", "_CORPUS_H"),
             "#include <stdint.h>",
             f"#define {macro} {len(points)}u"]

    def array(name, values):
        lines.append(f"static const uint32_t {name}[{macro}]={{")
        for i in range(0, len(values), 8):
            lines.append(" " + " ".join(f"0x{v:08x}U," for v in values[i:i + 8]))
        lines.append("};")

    array("input_bits", [p[0] for p in points])
    array("reference_bits", references)
    lines.append("#endif")
    return "\n".join(lines) + "\n"


def render_semantics(function):
    lines = [f"/* Frozen special-value table for {function} (f32 domain).",
             " * Each entry is broadcast to every lane in one call, so the aggregated",
             " * fflags of that call belong to this single input.",
             " */",
             "#include <stdint.h>",
             "static const uint32_t %s_semantic[][2]={" % function]
    lines.append(" " + " ".join("{0x%08xU,0x%08xU}," % (x, 0) for x, _ in SEMANTICS))
    lines.append("};")
    return "\n".join(lines) + "\n"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Materialize the frozen f32 accuracy corpus header from a frozen source corpus.",
        epilog="Deterministic: the same source bytes and --count always produce the same header.")
    parser.add_argument("--function", required=True, choices=tuple(m.CELL_FUNCTIONS))
    parser.add_argument("--source", required=True, type=Path,
                        help="frozen binary corpus (12-byte LE header + u32 triples)")
    parser.add_argument("--outdir", required=True, type=Path, help="new output directory")
    parser.add_argument("--mpfr-library", help="explicit MPFR library path")
    parser.add_argument("--print-sha", action="store_true", help="print header SHA256 only")
    args = parser.parse_args(argv)
    try:
        if args.outdir.exists():
            raise ValueError("--outdir must not exist: " + str(args.outdir))
        if not args.source.is_file():
            raise ValueError("--source must be a regular file")
        data, count, second, source_rows = read_source(args.source, args.function)
        source_bits = [row[0] for row in source_rows]
        if second != 0:
            raise ValueError("unary corpus header second field must be 0")
        source_sha = digest(data)
        total = sum(entry[1] for entry in SEGMENT_LAYOUT)
        points = build_points(args.function, source_bits, {k: v for k, v, _ in SEGMENT_LAYOUT})
        mpfr = m.MPFR(args.mpfr_library)
        # unstable counts only *active* points whose directed endpoints round to
        # different f32 values; non-finite inputs have no interval question.
        references, unstable = [], 0
        for x_bits, _segment, _source in points:
            bits, _agrees = reference_bits(mpfr, args.function, x_bits)
            references.append(bits)
        header = render_header(args.function, points, references)
        semantics = render_semantics(args.function)
        header_name = m.CELL_CORPUS[args.function][0]
        semantics_name = m.CELL_SEMANTICS
        manifest_name = m.CELL_MANIFEST
        header_sha = digest(header.encode("ascii"))
        if args.print_sha:
            print(header_sha)
            return 0
        args.outdir.mkdir(parents=True)
        (args.outdir / header_name).write_text(header, encoding="ascii")
        (args.outdir / semantics_name).write_text(semantics, encoding="ascii")
        manifest_rows = []
        cross_mismatch = 0
        cross_checked = 0
        for index, (x_bits, segment, source_text) in enumerate(points):
            kind = m.ieee_kind(x_bits, m.B32)
            active = "1" if kind in ("normal", "subnormal", "zero") else "0"
            agrees = "-"
            if active == "1":
                bounds, _signs, status = mpfr.bounds(args.function, x_bits, None, m.B32, 1024)
                if status != "ok":
                    raise ValueError(f"MPFR could not enclose index {index}: {status}")
                left = m.round_rne_bits(bounds[0], m.B32)
                right = m.round_rne_bits(bounds[1], m.B32)
                agrees = str(int(left == right))
                if agrees == "0":
                    unstable += 1
            if segment == "source-stride":
                source_ref = source_rows[int(source_text[7:-1])][2]
                cross_checked += 1
                cross_mismatch += int(source_ref != references[index])
            manifest_rows.append(dict(index=index, x_bits=f"{x_bits:08x}", z_bits="",
                                      reference_bits=f"{references[index]:08x}",
                                      segment=segment, expected_kind=kind, active=active,
                                      ref_agrees=agrees, source=source_text))
        with (args.outdir / manifest_name).open("w", newline="", encoding="utf-8") as stream:
            writer = csv.DictWriter(stream, lineterminator="\n",
                                    fieldnames=("index", "x_bits", "z_bits", "reference_bits",
                                                "segment", "expected_kind", "active",
                                                "ref_agrees", "source"))
            writer.writeheader()
            writer.writerows(manifest_rows)
        segments = {}
        for row in manifest_rows:
            entry = segments.setdefault(row["segment"], {"points": 0, "active": 0, "kinds": {}})
            entry["points"] += 1
            entry["active"] += int(row["active"])
            entry["kinds"][row["expected_kind"]] = entry["kinds"].get(row["expected_kind"], 0) + 1
        readme = ["# %s accuracy corpus" % args.function, "",
                  "本目录是精度工具的**冻结 fixture**，不是性能语料，也不是判定真值的来源。",
                  "判定真值由 `script/accuracy/mpfr_accuracy.py --cell-gate` 在判定时用"
                  " MPFR RNDD/RNDU 区间从 `x_bits` 重算；`reference_bits` 只是编码链交叉校验位型。",
                  "",
                  "## 来源与转换", "",
                  "| 项 | 值 |", "| --- | --- |",
                  f"| 来源文件 | `{args.source.name}` |",
                  f"| 来源 SHA256 | `{source_sha}` |",
                  f"| 来源点数 | {count} |",
                  f"| 转换脚本 | `script/accuracy/materialize_precision_corpus.py` |",
                  f"| 转换脚本 SHA256 | `{digest(Path(__file__).read_bytes())}` |",
                  f"| 复跑命令 | `python3 script/accuracy/materialize_precision_corpus.py --function {args.function} "
                  f"--source <来源语料> --outdir <新目录>` |",
                  f"| 输出点数 | {len(points)} |",
                  f"| 头文件 SHA256 | `{header_sha}` |",
                  f"| 字节序 | 小端（来源 12 字节头与 u32 记录均为小端） |",
                  f"| 顺序 | 按 manifest 的 `index` 0..{len(points) - 1}，段顺序见下表 |",
                  f"| MPFR 版本 | {mpfr.version}（{mpfr.path}） |",
                  f"| 参考精度 | 1024 bit RNDD/RNDU 区间的 RNE 中点 |",
                  f"| 有向端点不一致的点（活跃点内） | {unstable} |",
                  f"| 与来源自带参考位型交叉校验（source-stride） | {cross_checked} 点中不一致 {cross_mismatch} |",
                  "", "## 段覆盖", "",
                  "| 段 | 点数 | 活跃点 | f32 kind 分布 | 这一段考什么 |",
                  "| --- | --- | --- | --- | --- |"]
        for name, planned, purpose in SEGMENT_LAYOUT:
            entry = segments[name]
            kinds = ",".join(f"{k}:{v}" for k, v in sorted(entry["kinds"].items()))
            readme.append(f"| `{name}` | {entry['points']} | {entry['active']} | {kinds} | {purpose} |")
        readme += ["",
                   "`active=0` 表示该点没有有限真值（Inf/NaN），按特殊值语义判定（要求 qNaN 输出），"
                   "不计入数值覆盖；`active=1` 的点全部参与真值 ULP 判定。",
                   "",
                   "## 特殊值表", "",
                   "`%s` 里的每个输入会广播到一次调用的所有 lane，"
                   "使该次调用的聚合 fflags 归因于这一个输入：" % semantics_name, "",
                   "| 输入位型 | 含义 |", "| --- | --- |"]
        for bits, name in SEMANTICS:
            readme.append(f"| `0x{bits:08x}` | {name} |")
        readme += ["", "## 文件", "",
                   f"* `{header_name}` — C 头：`input_bits[{len(points)}]`、`reference_bits[{len(points)}]`",
                   f"* `{manifest_name}` — 逐点分类（段/kind/活跃/参考位型/来源下标）",
                   f"* `{semantics_name}` — 特殊值语义表",
                   "* `SHA256SUMS` — 本目录三个数据文件的 SHA256（不含本 README）", ""]
        (args.outdir / "README.md").write_text("\n".join(readme), encoding="utf-8")
        sums = []
        for name in (header_name, manifest_name, semantics_name):
            sums.append(f"{digest((args.outdir / name).read_bytes())}  {name}")
        (args.outdir / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="utf-8")
        print(f"{args.outdir}: {len(points)} points, header_sha256={header_sha} "
              f"mpfr={mpfr.version} unstable_refs={unstable} "
              f"source_cross_mismatch={cross_mismatch}/{cross_checked}")
        return 0
    except (ValueError, OSError, RuntimeError) as exc:
        print(f"materialize_precision_corpus: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
