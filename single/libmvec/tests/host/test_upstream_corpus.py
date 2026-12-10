"""Host-only checks for upstream input replay and the frozen reference format."""

import csv
from fractions import Fraction
from hashlib import sha256
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[2] / "script"
sys.path.insert(0, str(SCRIPT))
import generate_upstream_corpus as corpus  # noqa: E402

mp = corpus.mp


def rows(path):
    with path.open(encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))


def encode32(value):
    return f"{struct.unpack('<I', struct.pack('<f', value))[0]:08x}"


class LiteralAndTruthTests(unittest.TestCase):
    def test_types_double_rounding_and_signed_zero(self):
        for literal, fmt, expect in [
            ("-0.0", mp.B32, 0x80000000),
            ("-0", mp.B64, 0),
            ("-0x0p+0", mp.B64, 0x8000000000000000),
            ("0.9", mp.B64, 0x3FECCCCCCCCCCCCD),
            ("-0x1p-150", mp.B32, 0x80000000),
            ("0x1.000004p-150", mp.B32, 1),
            ("0x1.00000100000001p0", mp.B32, 0x3F800000),  # f64→f32 tie
            ("0x1.00000100000001p0f", mp.B32, 0x3F800001),
            ("0x1.000002p0f", mp.B64, 0x3FF0000020000000),
            ("0x1.fffffeffffffp127", mp.B32, 0x7F7FFFFF),
            ("0x1.ffffffp127", mp.B32, 0x7F800000),
            ("-INFINITY", mp.B32, 0xFF800000),
            ("NAN", mp.B64, 0x7FF8000000000000),
        ]:
            with self.subTest(literal=literal, width=fmt.width):
                self.assertEqual(corpus.literal_bits(literal, fmt), expect)
        for literal in ["0x.p0", "017", "1f", "1.0L", "NAN(x)", "1e+1000000", "(1.0+2.0)"]:
            with self.subTest(literal=literal), self.assertRaises(ValueError):
                corpus.literal_bits(literal, mp.B32)

    def test_precision_ladder_and_ambiguity(self):
        class Bounds:
            def point_bounds(self, op, first, second, fmt, precision):
                self.seen.append(precision)
                delta = Fraction(1, 1 << 22) if precision != self.resolve_at else Fraction(1, 1 << 25)
                return "ok", Fraction(1), 1 + delta, 1

        oracle = Bounds()
        oracle.resolve_at, oracle.seen = 1024, []
        self.assertEqual(mp.directed_rne_bits(oracle, "exp", 0, None, mp.B32, corpus.PRECISIONS), 0x3F800000)
        self.assertEqual(oracle.seen, [512, 1024])
        oracle.resolve_at, oracle.seen = None, []
        with self.assertRaisesRegex(RuntimeError, "ambiguous RNE reference"):
            mp.directed_rne_bits(oracle, "exp", 0, None, mp.B32, corpus.PRECISIONS)
        self.assertEqual(oracle.seen, [512, 1024, 2048])

    def test_special_contracts_and_binary_operations(self):
        ops = {op: (op, arity) for op, arity in [
            ("rec_sqrt", 1), ("powr", 2), ("pow", 2), ("atan2pi", 2), ("exp", 1), ("tanpi", 1)
        ]}
        oracle = mp.MPFR(operations=ops)
        for width, fmt in corpus.FORMATS.items():
            def ref(op, *args):
                arity = ops[op][1]
                name = "rsqrt" if op == "rec_sqrt" else op
                rule = name if name in {"rsqrt", "powr"} else ""
                fn = corpus.Function(name, width, ("x", "y")[:arity], ("value",), (op,), rule, "")
                return corpus.reference_bits(oracle, fn, tuple(corpus.literal_bits(x, fmt) for x in args))[0]

            posinf = fmt.expmask << fmt.frac
            self.assertEqual(ref("rec_sqrt", "-0.0"), fmt.sign | posinf)
            self.assertEqual(ref("rec_sqrt", "0.0"), posinf)
            self.assertEqual(ref("tanpi", "1.5"), fmt.sign | posinf)
            for a, b in [("-1", "2"), ("0", "0"), ("1", "INFINITY"), ("1", "-INFINITY"), ("INFINITY", "0")]:
                self.assertEqual(mp.ieee_kind(ref("powr", a, b), fmt), "nan", (width, a, b))
            one = corpus.literal_bits("1.0", fmt)
            self.assertEqual(ref("pow", "0", "0"), one)
            self.assertEqual(ref("powr", "4.0", "0.5"), corpus.literal_bits("2.0", fmt))
            self.assertEqual(ref("atan2pi", "-0.0", "-1.0"), fmt.sign | one)
            self.assertEqual(ref("exp", "1000"), posinf)
            self.assertEqual(ref("exp", "-1000"), 0)


class SyntheticCorpusTests(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.root = Path(root.name)

    def fixture(self, later=False):
        base = self.root / ("changed-task" if later else "initial-task")
        checkout, lock = base / "upstream", base / "recipes"
        checkout.mkdir(parents=True)
        lock.mkdir()
        # Different source subsets, names, formats, row content and identities.
        revision = sha256(base.name.encode()).hexdigest()[:40]
        source_rows, recipe_rows, spec_rows, abi = [], [], [], []

        def source(key, kind, rel, contents):
            path = (lock if kind == "reference" else checkout) / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            data = contents.encode("utf-8")
            path.write_bytes(data)
            rev = sha256(b"reference" + revision.encode()).hexdigest()[:40] if kind == "reference" else revision
            source_rows.append((key, kind, rel, rev, sha256(data).hexdigest()))

        def add_fn(name, width, args, results, ops, *, rule="", alias="", lines=(), header=""):
            spec_rows.append((name, width, args, results, ops, rule, alias))
            output_names = results.split(",")
            arity = len(args.split(",")) + (len(output_names) if len(output_names) > 1 else 0)
            abi.append(f"GLIBC_2.99 _ZGVsMx{'v' * arity}_{name} F\n")
            if alias:
                return
            typ = "float" if width == "f32" else "double"
            signature = ":".join([typ] * len(args.split(",")))
            ret = f"## ret: {typ}\n"
            if len(output_names) == 2:
                signature += f":<{typ} *>:<{typ} *>"
                ret = ""
            contents = f"## args: {signature}\n{ret}## name: unused\n0\n## name: chosen\n" + "\n".join(lines) + "\n"
            kind, directory = ("glibc-scalar", "benchtests") if arity == 3 else ("glibc-vector", "benchtests/libmvec")
            source(name, kind, f"{directory}/{name}-inputs", contents)
            recipe_rows.append((f"replay-{name}", name, "replay", name, "chosen", "", "", "", len(lines), header))

        if later:
            add_fn("hypotf", "f32", "x,y", "value", "hypot", lines=("3.0, 4.0", "5.0, -12.0"), header=0)
            source("another", "abi", "lists/one.abilist", "".join(abi))
        else:
            add_fn("erf", "f64", "x", "value", "erf", lines=("-0.0", "0x1.ffffep-2"))
            add_fn("erff", "f32", "x", "value", "erf", lines=("1.0", "2.0"), header=1)
            add_fn("atan2f", "f32", "y,x", "value", "atan2", lines=("1.0, -1.0", "-0.0, 1.0"))
            add_fn("sincos", "f64", "x", "sin,cos", "sin,cos", lines=("-0.0",))
            add_fn("log1pf", "f32", "x", "value", "log1p", lines=("-1.0", "1.0"))
            add_fn("logp1f", "f32", "x", "value", "", alias="log1pf")
            source("one", "abi", "lists/one.abilist", "".join(abi[:4]))
            source("two", "abi", "lists/two.abilist", "".join(abi[2:]))
            source("interval", "reference", "interval.txt", "[-10, 10]\n")
            source("lcg", "reference", "sampler.txt", "high 52 bits\n")
            recipe_rows.append(("lcg-atan", "atan2f", "lcg52", "interval,lcg", "", "-10", "10", "0xaae2", 5, ""))
        corpus.write_table(lock / "meta.tsv", corpus.META_FIELDS, spec_rows)
        corpus.write_table(lock / "sources.tsv", corpus.SOURCE_FIELDS, source_rows)
        corpus.write_table(lock / "recipes.tsv", corpus.RECIPE_FIELDS, recipe_rows)
        return checkout, lock / "recipes.tsv", base / "frozen"

    def test_reproducible_coverage_and_literal_order(self):
        glibc, recipes, out = self.fixture()
        self.assertEqual(corpus.generate(glibc, recipes, out), (6, 6))
        self.assertEqual(corpus.generate(glibc, recipes, out.with_name("again")), (6, 6))
        self.assertEqual((out / "SHA256SUMS").read_bytes(), (out.with_name("again") / "SHA256SUMS").read_bytes())
        for entry in (out / "SHA256SUMS").read_text().splitlines():
            digest, rel = entry.split("  ")
            self.assertEqual(sha256((out / rel).read_bytes()).hexdigest(), digest)
        coverage = {r["name"]: r for r in rows(out / "abi-coverage.tsv")}
        self.assertEqual((coverage["erf"]["precision"], coverage["erff"]["precision"]), ("f64", "f32"))
        self.assertEqual(coverage["atan2f"]["abis"], "one,two")
        self.assertEqual(coverage["logp1f"]["alias_of"], "log1pf")
        self.assertEqual(coverage["logp1f"]["recipes"], coverage["log1pf"]["recipes"])
        selected = rows(out / "replay-atan2f-samples.tsv")
        self.assertEqual(selected[0]["arg0_bits"], "3f800000")
        self.assertEqual(selected[0]["arg1_bits"], "bf800000")
        self.assertEqual(selected[0]["ref0_bits"], "4016cbe4")  # atan2(1, -1), not atan2(-1, 1)
        self.assertEqual(selected[1]["ref0_kind"], "negative_zero")
        self.assertEqual((selected[0]["source_position"], selected[1]["source_position"]), ("6", "7"))
        dual, = rows(out / "replay-sincos-samples.tsv")
        self.assertEqual((dual["arg1_bits"], dual["ref0_bits"], dual["ref1_bits"]),
                         ("", "8000000000000000", "3ff0000000000000"))
        self.assertEqual(rows(out / "replay-log1pf-samples.tsv")[0]["ref0_bits"], "ff800000")
        random = rows(out / "lcg-atan-samples.tsv")
        state = 0xaae2
        words = []
        for i, row in enumerate(random):
            self.assertEqual(int(row["source_position"]), 2 * i)
            for col in ("arg0_bits", "arg1_bits"):
                state = (state * 6364136223846793005 + 1) % (1 << 64)
                high = struct.unpack("<d", struct.pack("<Q", (1023 << 52) | (state >> 12)))[0]
                wanted = encode32(-10.0 + 20.0 * (high - 1.0))
                self.assertEqual(row[col], wanted)
                words.append(struct.pack("<I", int(wanted, 16)))
        group = next(r for r in rows(out / "groups.tsv") if r["id"] == "lcg-atan")
        self.assertEqual(group["input_sha256"], sha256(b"".join(words)).hexdigest())
        header = (out / "replay-erff" / "erff.h").read_text()
        self.assertIn("#define DATA_COUNT 2\n#define ORACLE_LIMIT 1\n", header)
        self.assertNotIn("second_bits", header)

    def test_changed_task_is_data_only(self):
        glibc, recipes, out = self.fixture(later=True)
        cli = subprocess.run([sys.executable, "-B", str(SCRIPT / "generate_upstream_corpus.py"), "--glibc-root",
                              str(glibc), "--recipes", str(recipes), "--output", str(out)],
                             capture_output=True, text=True, check=True)
        self.assertIn("1 typed ABI names, 1 frozen groups", cli.stdout)
        first, second = rows(out / "replay-hypotf-samples.tsv")
        self.assertEqual((first["ref0_bits"], second["ref0_bits"]), ("40a00000", "41500000"))
        self.assertIn("second_bits", (out / "replay-hypotf" / "hypotf.h").read_text())
        source = (SCRIPT / "generate_upstream_corpus.py").read_text()
        self.assertNotRegex(source, r"\b[0-9a-f]{40}(?:[0-9a-f]{24})?\b|\.dsh/tasks/")
        self.assertNotRegex(source, r"_ZGV[a-zA-Z][NM](?:\d+|x)v+_[a-z][a-z0-9_]*")

    def tamper(self, glibc, recipes, rel, old, new, rehash):
        target = glibc / rel
        data = target.read_bytes()
        self.assertIn(old, data)
        updated = data.replace(old, new)
        target.write_bytes(updated)
        if rehash:
            lock = recipes.with_name("sources.tsv")
            lock.write_text(lock.read_text().replace(sha256(data).hexdigest(), sha256(updated).hexdigest()))

    def test_digest_failure_does_not_publish(self):
        glibc, recipes, out = self.fixture(later=True)
        self.tamper(glibc, recipes, "benchtests/libmvec/hypotf-inputs", b"3.0", b"9.0", False)
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            corpus.generate(glibc, recipes, out)
        self.assertFalse(out.exists())

    def test_type_failure_after_source_authentication(self):
        glibc, recipes, out = self.fixture(later=True)
        self.tamper(glibc, recipes, "benchtests/libmvec/hypotf-inputs", b"float:float", b"double:double", True)
        with self.assertRaisesRegex(ValueError, "signature mismatch"):
            corpus.generate(glibc, recipes, out)
        self.assertFalse(out.exists())

    def test_group_too_short_and_ineligible_header(self):
        glibc, recipes, out = self.fixture(later=True)
        original = recipes.read_text()
        recipes.write_text(original.replace("\tchosen\t", "\tunused\t"))
        with self.assertRaisesRegex(ValueError, "group 'unused' has 1 rows, need 2"):
            corpus.generate(glibc, recipes, out)
        self.assertFalse(out.exists())
        recipes.write_text(original)
        self.tamper(glibc, recipes, "benchtests/libmvec/hypotf-inputs", b"3.0, 4.0", b"0.0, 4.0", True)
        with self.assertRaisesRegex(ValueError, "finite-normal seed"):
            corpus.generate(glibc, recipes, out)
        self.assertFalse(out.exists())

    def test_bad_alias_and_unresolved_reference(self):
        glibc, recipes, out = self.fixture()
        meta = recipes.with_name("meta.tsv")
        original = meta.read_text()
        meta.write_text(original.replace("\t\t\tlog1pf\n", "\t\t\terff\n"))
        with self.assertRaisesRegex(ValueError, "invalid mathematical alias"):
            corpus.generate(glibc, recipes, out)
        meta.write_text(original)
        with patch.object(mp, "directed_rne_bits", side_effect=RuntimeError("ambiguous RNE reference")):
            with self.assertRaisesRegex(ValueError, r"row 0.*ambiguous RNE reference"):
                corpus.generate(glibc, recipes, out)
        self.assertFalse(out.exists())

    def test_existing_output_untouched(self):
        glibc, recipes, out = self.fixture()
        out.mkdir()
        marker = out / "keep"
        marker.write_text("sentinel")
        with self.assertRaises(FileExistsError):
            corpus.generate(glibc, recipes, out)
        self.assertEqual(marker.read_text(), "sentinel")


if __name__ == "__main__":
    unittest.main()
