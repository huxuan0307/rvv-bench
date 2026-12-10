#!/usr/bin/env python3
"""从显式锁定的 glibc 样本和均匀区间配方生成离线 f32/f64 语料。"""

import argparse
from collections import Counter
import csv
from dataclasses import dataclass
from fractions import Fraction
from hashlib import sha256
from pathlib import Path, PurePosixPath
import re
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent / "accuracy"))
import mpfr_accuracy as mp  # noqa: E402


SOURCE_FIELDS = ("id", "kind", "path", "revision", "sha256")
META_FIELDS = ("name", "precision", "args", "results", "mpfr_ops", "rule", "alias_of")
RECIPE_FIELDS = ("id", "name", "kind", "sources", "group", "lo", "hi", "seed", "count", "header_limit")
REPLAY_KINDS = {"glibc-vector", "glibc-scalar"}
FORMATS = {"f32": mp.B32, "f64": mp.B64}
PRECISIONS = (512, 1024, 2048)
TOKEN = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]*")
NAME = re.compile(r"[a-z][a-z0-9_]*")
ABI_SYMBOL = re.compile(r"_ZGV[A-Za-z][NM](?:[1-9][0-9]*|x)(v+)_([a-z][a-z0-9_]*)")
HEX = re.compile(r"([+-]?)0[xX]([0-9A-Fa-f]*)(?:\.([0-9A-Fa-f]*))?[pP]([+-]?[0-9]+)([fF]?)")
DEC = re.compile(r"([+-]?)([0-9]+(?:\.[0-9]*)?|\.[0-9]+)([eE][+-]?[0-9]+)?([fF]?)")
KINDS = ("normal", "subnormal", "zero", "inf", "nan")
# MPFR has many other routines with incompatible prototypes. Do not let a TSV
# select arbitrary FFI signatures. This is the supported real-valued API, not
# a selection of workloads or ABI names to generate by default.
UNARY_OPS = frozenset("""
    acos acosh acospi asin asinh asinpi atan atanh atanpi cbrt cos cosh cospi erf erfc
    exp exp10 exp10m1 exp2 exp2m1 expm1 log log10 log10p1 log1p log2 log2p1 rec_sqrt
    sin sinh sinpi sqrt tan tanh tanpi
""".split())
BINARY_OPS = frozenset("atan2 atan2pi hypot pow powr".split())
MATH_ALIASES = {"logp1": "log1p"}
MASK64 = (1 << 64) - 1


@dataclass(frozen=True)
class Source:
    id: str
    kind: str
    path: str
    revision: str
    digest: str
    text: str


@dataclass(frozen=True)
class Function:
    name: str
    precision: str
    args: tuple
    results: tuple
    ops: tuple
    rule: str
    alias: str

    @property
    def fmt(self):
        return FORMATS[self.precision]

    @property
    def ctype(self):
        return "float" if self.precision == "f32" else "double"


@dataclass(frozen=True)
class Recipe:
    id: str
    function: Function
    kind: str
    sources: tuple
    group: str
    lo: str
    hi: str
    seed: str
    count: int
    header_limit: int | None


def parse_table(path, fields, data):
    text = data.decode("utf-8")
    if "\r" in text or not text.endswith("\n"):
        raise ValueError(f"{path}: expected UTF-8 with LF-terminated rows")
    header, *rows = text[:-1].split("\n")
    if header.split("\t") != list(fields):
        raise ValueError(f"{path}: expected header {' '.join(fields)}")
    for line, row in enumerate(rows, 2):
        parts = row.split("\t")
        if len(parts) != len(fields) or any(p != p.strip() or not p.isprintable() for p in parts if p):
            raise ValueError(f"{path}:{line}: invalid TSV row")
        yield f"{path}:{line}", dict(zip(fields, parts))


def put_unique(table, key, value, where):
    if key in table:
        raise ValueError(f"{where}: duplicate key {key!r}")
    table[key] = value


def source_path(root, rel, where):
    p = PurePosixPath(rel)
    if (not rel or p.is_absolute() or p.as_posix() != rel or ".." in p.parts
            or "\\" in rel):
        raise ValueError(f"{where}: expected a normalized source-relative path, got {rel!r}")
    full = (root / p).resolve(strict=True)
    if not full.is_relative_to(root) or not full.is_file():
        raise ValueError(f"{where}: {rel!r} is not a file inside {root}")
    return full


def load_sources(path, data, glibc):
    sources = {}
    for where, row in parse_table(path, SOURCE_FIELDS, data):
        sid, kind, rel, revision, digest = (row[k] for k in SOURCE_FIELDS)
        if (not TOKEN.fullmatch(sid) or kind not in REPLAY_KINDS | {"abi", "reference"}
                or not re.fullmatch(r"[0-9a-f]{40}|[0-9a-f]{64}", revision)
                or not re.fullmatch(r"[0-9a-f]{64}", digest)):
            raise ValueError(f"{where}: invalid source identity")
        root = path.parent if kind == "reference" else glibc
        actual = source_path(root, rel, where).read_bytes()
        if sha256(actual).hexdigest() != digest:
            raise ValueError(f"{where}: SHA-256 mismatch for {sid} ({rel})")
        put_unique(sources, sid, Source(sid, kind, rel, revision, digest, actual.decode("utf-8")), where)
    if len({src.revision for src in sources.values() if src.kind != "reference"}) != 1:
        raise ValueError(f"{path}: ABI and replay sources must pin one glibc revision")
    return sources


def parse_abis(sources):
    abis = {}
    for src in sources.values():
        if src.kind != "abi":
            continue
        entries = {}
        for line, row in enumerate(src.text.splitlines(), 1):
            parts = row.split()
            if not parts or row.lstrip().startswith("#"):
                continue
            if len(parts) >= 2 and not parts[1].startswith("_ZGV"):
                continue
            match = ABI_SYMBOL.fullmatch(parts[1]) if len(parts) == 3 and parts[2] == "F" else None
            if not match:
                raise ValueError(f"{src.path}:{line}: unsupported vector ABI row {row!r}")
            arity, name = len(match[1]), match[2]
            if entries.setdefault(name, arity) != arity:
                raise ValueError(f"{src.path}:{line}: inconsistent ABI arity for {name}")
        if not entries:
            raise ValueError(f"{src.path}: empty vector ABI list")
        abis[src.id] = entries
    if not abis:
        raise ValueError("sources.tsv must supply at least one vector ABI list")
    return abis


def load_functions(path, data, abis):
    functions = {}
    for where, row in parse_table(path, META_FIELDS, data):
        name, precision, args, results, ops, rule, alias = (row[k] for k in META_FIELDS)
        if not NAME.fullmatch(name) or precision not in FORMATS or (precision == "f32" and not name.endswith("f")):
            raise ValueError(f"{where}: invalid typed function name or precision")
        family = name[:-1] if precision == "f32" else name
        args, results = tuple(args.split(",")), tuple(results.split(","))
        ops = tuple(ops.split(",")) if ops else ()
        if alias:
            suffix = "f" if precision == "f32" else ""
            if ops or rule or family not in MATH_ALIASES or alias != MATH_ALIASES[family] + suffix:
                raise ValueError(f"{where}: invalid mathematical alias {name} -> {alias}")
        else:
            expected_ops = {"sincos": ("sin", "cos"), "rsqrt": ("rec_sqrt",)}.get(family, (family,))
            expected_rule = family if family in {"rsqrt", "powr"} else ""
            if expected_ops[0] in BINARY_OPS:
                expected_args = ("y", "x") if family in {"atan2", "atan2pi"} else ("x", "y")
            elif all(op in UNARY_OPS for op in expected_ops):
                expected_args = ("x",)
            else:
                raise ValueError(f"{where}: unsupported MPFR value operation for {name}")
            expected_results = ("sin", "cos") if family == "sincos" else ("value",)
            if (ops, rule, args, results) != (expected_ops, expected_rule, expected_args, expected_results):
                raise ValueError(f"{where}: invalid mathematical signature or oracle for {name}")
        put_unique(functions, name, Function(name, precision, args, results, ops, rule, alias), where)
    names = set().union(*abis.values())
    if names != functions.keys():
        raise ValueError(f"{path}: ABI coverage mismatch: missing={sorted(names - functions.keys())}, "
                         f"extra={sorted(functions.keys() - names)}")
    for name, fn in functions.items():
        narg = len(fn.args) + (len(fn.results) if len(fn.results) > 1 else 0)
        for sid, entries in abis.items():
            if name in entries and entries[name] != narg:
                raise ValueError(f"{path}: {name} signature disagrees with vector arguments in {sid}")
        if fn.alias:
            target = functions.get(fn.alias)
            if (not target or target.alias
                    or (target.precision, target.args, target.results) != (fn.precision, fn.args, fn.results)):
                raise ValueError(f"{path}: {name} has an invalid or non-canonical alias target {fn.alias!r}")
    return functions


def decimal_count(text, where, field, minimum):
    if not re.fullmatch(r"[0-9]{1,10}", text) or not minimum <= int(text) < 2**32:
        raise ValueError(f"{where}: invalid {field}: {text!r}")
    return int(text)


def load_recipes(path, data, functions, sources):
    recipes = {}
    primary = set()
    groups = set()
    for where, row in parse_table(path, RECIPE_FIELDS, data):
        rid, name, kind, refs, group, lo, hi, seed, count, limit = (row[k] for k in RECIPE_FIELDS)
        fn = functions.get(name)
        srcids = refs.split(",")
        if (not TOKEN.fullmatch(rid) or not fn or fn.alias or len(set(srcids)) != len(srcids)
                or any(key not in sources for key in srcids)):
            raise ValueError(f"{where}: invalid recipe id, non-canonical function or source id")
        refs = tuple(sources[key] for key in srcids)
        count = decimal_count(count, where, "count", 1)
        limit = decimal_count(limit, where, "header_limit", 0) if limit else None
        if limit is not None and len(fn.results) != 1:
            raise ValueError(f"{where}: legacy header cannot store {len(fn.results)} results")
        if kind == "replay":
            if len(refs) != 1 or refs[0].kind not in REPLAY_KINDS or lo or hi or seed:
                raise ValueError(f"{where}: replay requires one glibc input and no interval or seed")
            if PurePosixPath(refs[0].path).name != f"{name}-inputs":
                raise ValueError(f"{where}: replay source filename does not match {name}")
            primary.add(name)
            key = (name, kind, tuple(srcids), group)
        elif kind == "lcg52":
            if (group or not all(src.kind == "reference" for src in refs)
                    or len({src.revision for src in refs}) != 1
                    or not re.fullmatch(r"0x[0-9a-fA-F]{1,16}", seed)):
                raise ValueError(f"{where}: lcg52 requires pinned references, bounds and a 64-bit hex seed")
            # Validate the rounded endpoints, not only the input text.
            try:
                left, right = interval(lo, hi)
            except ValueError as exc:
                raise ValueError(f"{where}: {exc}") from exc
            key = (name, kind, tuple(srcids), left, right, int(seed, 16))
        else:
            raise ValueError(f"{where}: unsupported recipe kind {kind!r}")
        if key in groups:
            raise ValueError(f"{where}: duplicate workload for {name}")
        groups.add(key)
        put_unique(recipes, rid, Recipe(rid, fn, kind, refs, group, lo, hi, seed, count, limit), where)
    missing = {fn.name for fn in functions.values() if not fn.alias} - primary
    if missing:
        raise ValueError(f"{path}: missing primary glibc workload for {', '.join(sorted(missing))}")
    return recipes


def literal_bits(literal, fmt):
    """Evaluate the supported C literal forms, including f64→f32 initializer conversion."""
    if len(literal) > 256:
        raise ValueError(f"numeric literal too long: {literal[:32]}…")
    special = re.fullmatch(r"([+-]?)(INFINITY|NAN)", literal)
    if special:
        sign = fmt.sign if special[1] == "-" else 0
        quiet = (1 << (fmt.frac - 1)) if special[2] == "NAN" else 0
        return sign | (fmt.expmask << fmt.frac) | quiet
    match = HEX.fullmatch(literal)
    if match:
        sign, integer, frac, power, suffix = match.groups()
        frac = frac or ""
        if not (integer or frac) or abs(int(power)) > 16384:
            raise ValueError(f"invalid hexadecimal floating literal {literal!r}")
        value = int(integer + frac, 16) * mp.power2(int(power) - 4 * len(frac))
        negative_zero = sign == "-"
    else:
        match = DEC.fullmatch(literal)
        if not match:
            raise ValueError(f"unsupported C literal {literal!r}")
        sign, digits, exponent, suffix = match.groups()
        if not exponent and "." not in digits:
            # Accept decimal integers, not C octal notation or integer suffixes.
            if suffix or (len(digits) > 1 and digits.startswith("0")) or int(digits) >= 2**63:
                raise ValueError(f"unsupported C integer literal {literal!r}")
            return mp.round_rne_bits(Fraction(int(literal)), fmt)
        if exponent and abs(int(exponent[1:])) > 4096:
            raise ValueError(f"decimal exponent out of supported range: {literal!r}")
        value = Fraction(digits + (exponent or ""))
        negative_zero = sign == "-"
    value = -value if sign == "-" else value
    origin = mp.B32 if suffix else mp.B64
    bits = mp.round_rne_bits(value, origin, zero_negative=negative_zero)
    if origin == fmt:
        return bits
    if mp.ieee_kind(bits, origin) == "inf":
        return (fmt.sign if negative_zero else 0) | (fmt.expmask << fmt.frac)
    return mp.round_rne_bits(mp.ieee_fraction(bits, origin), fmt, zero_negative=negative_zero)


def interval(lo, hi):
    bits = [literal_bits(bound, mp.B64) for bound in (lo, hi)]
    if any(mp.ieee_kind(b, mp.B64) in {"inf", "nan"} for b in bits):
        raise ValueError(f"non-finite interval [{lo},{hi}]")
    left, right = (mp.ieee_fraction(b, mp.B64) for b in bits)
    if (left >= right or mp.ieee_kind(mp.round_rne_bits(right - left, mp.B64), mp.B64) == "inf"):
        raise ValueError(f"invalid f64 interval [{lo},{hi}]")
    return left, right


def lcg_rows(recipe):
    left, right = interval(recipe.lo, recipe.hi)
    width = mp.ieee_fraction(mp.round_rne_bits(right - left, mp.B64), mp.B64)
    state = int(recipe.seed, 16)
    for index in range(recipe.count):
        words = []
        for _ in recipe.function.args:
            state = (6364136223846793005 * state + 1) & MASK64
            product = width * Fraction(state >> 12, 1 << 52)
            product = mp.ieee_fraction(mp.round_rne_bits(product, mp.B64), mp.B64)
            bits = mp.round_rne_bits(left + product, mp.B64)
            if recipe.function.fmt == mp.B32:
                bits = mp.round_rne_bits(mp.ieee_fraction(bits, mp.B64), mp.B32,
                                         zero_negative=bool(bits & mp.B64.sign))
            words.append(bits)
        yield index * len(words), tuple(words)


def replay_rows(recipe):
    src, = recipe.sources
    fn = recipe.function
    directives = {}
    selected = []
    group = ""
    seen_groups = set()
    have_samples = False
    for lineno, line in enumerate(src.text.splitlines(), 1):
        line = line.strip()
        where = f"{src.path}:{lineno}"
        if line.startswith("##"):
            key, sep, value = line[2:].partition(":")
            key, value = key.strip(), value.strip()
            if not sep or key not in {"args", "ret", "name", "includes"}:
                raise ValueError(f"{where}: unsupported benchmark directive {line!r}")
            if key == "name":
                group = value
            elif key in {"args", "ret"}:
                if have_samples:
                    raise ValueError(f"{where}: late signature directive {key}")
                put_unique(directives, key, value, where)
            continue
        data = line.partition("#")[0].strip()
        if not data:
            continue
        have_samples = True
        seen_groups.add(group)
        if group == recipe.group:
            selected.append((lineno, data))
    inputs = [fn.ctype] * len(fn.args)
    if len(fn.results) == 2:
        signature, ret = inputs + [f"<{fn.ctype} *>"] * 2, ""
    else:
        signature, ret = inputs, fn.ctype
    args = [a.strip() for a in directives.get("args", "").split(":")]
    if args != signature or directives.get("ret", "") != ret:
        raise ValueError(f"{src.path}: signature mismatch for {fn.name}: args={args}, ret={directives.get('ret')!r}")
    if len(selected) < recipe.count:
        raise ValueError(f"{src.path}: group {recipe.group!r} has {len(selected)} rows, "
                         f"need {recipe.count}; non-empty groups: {sorted(seen_groups)}")
    for lineno, data in selected[:recipe.count]:
        parts = data.split(",")
        if len(parts) != len(fn.args):
            raise ValueError(f"{src.path}:{lineno}: expected {len(fn.args)} operands: {data}")
        try:
            yield lineno, tuple(literal_bits(t.strip(), fn.fmt) for t in parts)
        except ValueError as exc:
            raise ValueError(f"{src.path}:{lineno}: {exc}") from exc


def reference_bits(oracle, fn, words):
    if fn.rule == "rsqrt" and words == (fn.fmt.sign,):
        # mpfr_rec_sqrt(-0) returns +Inf; the C rsqrt contract requires -Inf.
        return (fn.fmt.sign | (fn.fmt.expmask << fn.fmt.frac),)
    # mpfr_powr, not mpfr_pow, supplies the nonnegative-base/NaN contract.
    first, second = words[0], words[1] if len(words) == 2 else None
    return tuple(mp.directed_rne_bits(oracle, op, first, second, fn.fmt, PRECISIONS) for op in fn.ops)


def bit_text(word, fmt):
    return f"{word:0{fmt.width // 4}x}"


def write_table(path, fields, rows):
    with path.open("w", encoding="utf-8", newline="") as f:
        writer = csv.writer(f, delimiter="\t", lineterminator="\n", quoting=csv.QUOTE_NONE, quotechar=None)
        writer.writerow(fields)
        writer.writerows(rows)


def checksum_data(path, files):
    return "".join(f"{sha256((path / f).read_bytes()).hexdigest()}  {f}\n" for f in sorted(files))


def write_header(out, recipe, vectors):
    fn = recipe.function
    suffix = "U" if fn.precision == "f32" else "ULL"
    text = ["/* Frozen upstream corpus. References are MPFR-proven RNE bits. */",
            "#include <stdint.h>", f"#define DATA_COUNT {recipe.count}",
            f"#define ORACLE_LIMIT {recipe.header_limit}"]
    for field, words in vectors:
        literals = [f"0x{bit_text(word, fn.fmt)}{suffix}" for word in words]
        rows = (", ".join(literals[i:i + 4]) for i in range(0, len(literals), 4))
        text.extend([f"static const uint{fn.fmt.width}_t {field}[DATA_COUNT] = {{",
                     "  " + ",\n  ".join(rows), "};"])
    directory = out / recipe.id
    directory.mkdir()
    name = f"{fn.name}.h"
    (directory / name).write_text("\n".join(text) + "\n", encoding="utf-8")
    (directory / "SHA256SUMS").write_text(checksum_data(directory, [name]), encoding="utf-8")
    return f"{recipe.id}/{name}"


def produce_group(out, recipe, oracle):
    fn = recipe.function
    rows = replay_rows(recipe) if recipe.kind == "replay" else lcg_rows(recipe)
    src = ",".join(s.id for s in recipe.sources)
    input_hash = sha256()
    kinds = Counter()
    args_cols = [[] for _ in fn.args]
    ref_col = []
    header_errors = 0
    replay_file = f"{recipe.id}-samples.tsv"

    def encode(words):
        return [*(bit_text(v, fn.fmt) for v in words), *([""] * (2 - len(words)))]

    def sample_rows():
        nonlocal header_errors
        for index, (source_pos, args) in enumerate(rows):
            for v in args:
                input_hash.update(v.to_bytes(fn.fmt.width // 8, "little"))
            try:
                refs = reference_bits(oracle, fn, args)
            except (RuntimeError, ValueError) as exc:
                raise ValueError(f"{recipe.id}: row {index}, source position {source_pos}, "
                                 f"{fn.name}({','.join(encode(args)[:len(args)])}): {exc}") from exc
            tags = [mp.ieee_kind(v, fn.fmt) for v in refs]
            kinds.update(tags)
            if recipe.header_limit is not None:
                if any(mp.ieee_kind(v, fn.fmt) != "normal" for v in args) or tags[0] in {"inf", "nan"}:
                    header_errors += 1
                for col, v in zip(args_cols, args):
                    col.append(v)
                ref_col.append(refs[0])
            yield [index, source_pos, *encode(args), *encode(refs),
                   *(mp.ieee_detailed_kind(v, fn.fmt) for v in refs), *([""] * (2 - len(refs)))]

    write_table(out / replay_file, ("index", "source_position", "arg0_bits", "arg1_bits", "ref0_bits",
                                   "ref1_bits", "ref0_kind", "ref1_kind"), sample_rows())
    header = ""
    if recipe.header_limit is not None:
        if header_errors:
            raise ValueError(f"{recipe.id}: {header_errors} rows violate finite-normal seed / finite reference contract")
        vectors = list(zip(("input_bits", "second_bits"), args_cols)) + [("reference_bits", ref_col)]
        header = write_header(out, recipe, vectors)
    return [recipe.id, fn.name, fn.precision, recipe.kind, src, recipe.group, recipe.lo, recipe.hi,
            recipe.seed, recipe.count, input_hash.hexdigest(), replay_file, header,
            *(kinds[tag] for tag in KINDS)]


def generate(glibc_root, recipes_path, output, library=None):
    glibc_root = Path(glibc_root).resolve(strict=True)
    recipes_path = Path(recipes_path).resolve(strict=True)
    output = Path(output)
    if output.name in {"", ".", ".."}:
        raise ValueError("--output must name a new directory")
    output = output.parent.resolve(strict=True) / output.name
    if output.exists() or output.is_symlink():
        raise FileExistsError(f"output already exists: {output}")
    source_path_ = recipes_path.with_name("sources.tsv")
    meta_path = recipes_path.with_name("meta.tsv")
    source_data, meta_data, recipe_data = (p.read_bytes() for p in (source_path_, meta_path, recipes_path))
    sources = load_sources(source_path_, source_data, glibc_root)
    abis = parse_abis(sources)
    functions = load_functions(meta_path, meta_data, abis)
    recipes = load_recipes(recipes_path, recipe_data, functions, sources)
    operations = {op: (op, len(fn.args)) for fn in functions.values() for op in fn.ops}
    oracle = mp.MPFR(library, operations=operations)
    version = re.match(r"([0-9]+)\.([0-9]+)", oracle.version)
    if not version or (int(version[1]), int(version[2])) < (4, 2):
        raise ValueError(f"MPFR 4.2 or later is required; found {oracle.version}")
    by_name = {name: [] for name in functions}
    # Stage on the same filesystem. Publish only after every oracle, header
    # and checksum succeeds; an existing directory is never replaced.
    with tempfile.TemporaryDirectory(dir=output.parent, prefix=f".{output.name}-") as temp:
        staged = Path(temp) / "corpus"
        staged.mkdir()
        summaries = []
        for rid in sorted(recipes):
            recipe = recipes[rid]
            summaries.append(produce_group(staged, recipe, oracle))
            by_name[recipe.function.name].append(rid)
        coverage = []
        for name, fn in sorted(functions.items()):
            coverage.append((name, fn.precision, ",".join(fn.args), ",".join(fn.results),
                             ",".join(sid for sid in sorted(abis) if name in abis[sid]), fn.alias,
                             ",".join(by_name[fn.alias or name])))
        write_table(staged / "abi-coverage.tsv", ("name", "precision", "args", "results", "abis", "alias_of", "recipes"), coverage)
        write_table(staged / "groups.tsv", ("id", "name", "precision", "kind", "sources", "group", "lo", "hi",
                                          "seed", "count", "input_sha256", "samples", "legacy_header",
                                          *(f"refs_{k}" for k in KINDS)), summaries)
        write_table(staged / "identity.tsv", ("key", "value"), [
            ("format_version", 1), ("mpfr_version", oracle.version),
            ("precisions", ",".join(map(str, PRECISIONS))),
            ("sources_sha256", sha256(source_data).hexdigest()),
            ("meta_sha256", sha256(meta_data).hexdigest()),
            ("recipes_sha256", sha256(recipe_data).hexdigest()),
        ])
        files = [p.relative_to(staged).as_posix() for p in staged.rglob("*") if p.is_file()]
        (staged / "SHA256SUMS").write_text(checksum_data(staged, files), encoding="utf-8")
        # Reserve our own empty name using mkdir(O_EXCL semantics), so a
        # concurrent writer cannot have its pre-existing output replaced.
        output.mkdir()
        try:
            staged.rename(output)
        except OSError:
            output.rmdir()
            raise
    return len(functions), len(recipes)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--glibc-root", type=Path, required=True, help="显式 glibc 源树（只读）")
    parser.add_argument("--recipes", type=Path, required=True, help="配方 TSV；同目录含 meta.tsv、sources.tsv")
    parser.add_argument("--output", type=Path, required=True, help="新的语料目录（父目录须存在）")
    parser.add_argument("--mpfr-library", help="MPFR 4.2+ 共享库，可指定绝对路径")
    args = parser.parse_args(argv)
    try:
        functions, groups = generate(args.glibc_root, args.recipes, args.output, args.mpfr_library)
    except (OSError, RuntimeError, ValueError) as exc:
        parser.exit(1, f"corpus: {exc}\n")
    print(f"corpus: {functions} typed ABI names, {groups} frozen groups")


if __name__ == "__main__":
    main()
