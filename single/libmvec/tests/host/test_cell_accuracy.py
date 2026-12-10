#!/usr/bin/env python3
"""Host-only tests: the opt-in f32 VLA single-cell accuracy chain
(baseline, directed and peer roles).

两侧都覆盖：采集侧（rounding_accuracy.py）的注册、单 LMUL 选格与坏语料拒绝；
判定侧（mpfr_accuracy.py）的语料身份钉死、COMPLETE 台账一致性、双阈值同源判定
与四件套证据落盘。不需要仿真器或工具链。
"""
import array
import contextlib
import csv
from fractions import Fraction
import gzip
import hashlib
import importlib.util
import io
import re
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock
from unittest.mock import patch as _module_patch


def _load_script(name, relative):
    path = Path(__file__).resolve().parents[2] / 'script' / relative
    spec = importlib.util.spec_from_file_location('_libmvec_cell_' + name, path)
    module = importlib.util.module_from_spec(spec)
    with _module_patch.dict(sys.modules, {spec.name: module}):
        spec.loader.exec_module(module)
    return module


r = _load_script('rounding_accuracy', 'accuracy/rounding_accuracy.py')
m = _load_script('mpfr_accuracy', 'accuracy/mpfr_accuracy.py')
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'script'))
import function_registry as registry  # noqa: E402

# 三个 f32 单格角色由注册表给出；测试不再写死函数名。
BASELINE = registry.role('cell_baseline')
DIRECTED = registry.role('cell_directed')
PEER = registry.role('cell_peer')
CELL_FUNCTIONS = registry.ACCURACY_CELL_FUNCTIONS
HEADER = registry.CELL_FIXTURES[BASELINE][0]
UNIT_HEADER = registry.CELL_FIXTURES[DIRECTED][0]
LOGF_UNIT_HEADER = registry.CELL_FIXTURES[PEER][0]
SANITY_XS = (0x3F000000, 0x3F800000, 0x40490FDB, 0x7F800000)


def corpus_header(xs, refs=None, count=None):
    refs = list(refs if refs is not None else xs)
    declared = len(xs) if count is None else count

    def array(name, values):
        body = ''.join('0x%08xU,' % value for value in values)
        return 'static const uint32_t %s[COSF_ACCURACY_COUNT]={%s};' % (name, body)

    return ('#ifndef COSF_ACCURACY_CORPUS_H\n#define COSF_ACCURACY_CORPUS_H\n'
            '#include <stdint.h>\n#define COSF_ACCURACY_COUNT %du\n%s\n%s\n#endif\n'
            % (declared, array('input_bits', xs), array('reference_bits', refs)))


def semantics_header(pairs):
    body = ''.join('{0x%08xU,0x%08xU},' % (x, z) for x, z in pairs)
    return ('#include <stdint.h>\n'
            'static const uint32_t %s_semantic[][2]={\n %s\n};\n' % (BASELINE, body))


def write_corpus(directory, xs, refs=None, pairs=None, manifest=None):
    """Write a synthetic frozen corpus triple and return its header SHA256."""
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    text = corpus_header(xs, refs)
    (directory / HEADER).write_text(text, encoding='ascii')
    (directory / r.CELL_SEMANTICS).write_text(
        semantics_header(pairs if pairs is not None else [(0x3F800000, 0)]), encoding='utf-8')
    rows = manifest
    if rows is None:
        resolved = list(refs if refs is not None else xs)
        rows = [dict(index=i, x_bits='%08x' % x, reference_bits='%08x' % resolved[i],
                     segment='synthetic', expected_kind=m.ieee_kind(x, m.B32),
                     active='0' if m.ieee_kind(x, m.B32) in ('nan', 'inf') else '1',
                     source='synthetic[%d]' % i) for i, x in enumerate(xs)]
    with (directory / m.CELL_MANIFEST).open('w', newline='', encoding='utf-8') as stream:
        writer = csv.DictWriter(stream, lineterminator='\n',
                                fieldnames=m.CELL_MANIFEST_FIELDS)
        writer.writeheader()
        writer.writerows(rows)
    return hashlib.sha256(text.encode('ascii')).hexdigest()


def directed_corpus_header(xs, refs=None, count=None):
    refs = list(refs if refs is not None else xs)
    declared = len(xs) if count is None else count

    def array(name, values):
        body = ''.join('0x%08xU,' % value for value in values)
        return 'static const uint32_t %s[UNIT_COUNT]={%s};' % (name, body)

    return ('#ifndef EXPF_UNIT_H\n#define EXPF_UNIT_H\n'
            '#include <stdint.h>\n#define UNIT_COUNT %du\n#define UNIT_LIMIT 2\n'
            '%s\n%s\n#endif\n'
            % (declared, array('unit_input', xs), array('unit_reference', refs)))


def unit_semantic_source(pairs):
    body = ','.join('0x%08xU' % x for x, _z in pairs)
    return ('#include <stdint.h>\n'
            '#if SINGLE\nstatic const bits_t special[]={%s};\n#else\n'
            'static const bits_t special[]={0};\n#endif\n' % body)


def write_directed_corpus(directory, xs, refs=None):
    """Write the synthetic frozen directed unit corpus; returns its header SHA256."""
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    text = directed_corpus_header(xs, refs)
    (directory / UNIT_HEADER).write_text(text, encoding='ascii')
    return hashlib.sha256(text.encode('ascii')).hexdigest()


class RegistrationTests(unittest.TestCase):
    def test_cell_functions_are_opt_in_only(self):
        for function in (BASELINE, DIRECTED, PEER):
            with self.subTest(function=function):
                self.assertNotIn(function, r.FUNCTIONS)
                self.assertNotIn(function, m.FUNCTIONS)
                self.assertIn(function, r.ALL_FUNCTIONS)
                self.assertIn(function, m.ALL_FUNCTIONS)
        self.assertEqual({*r.CELL_FUNCTIONS}, {BASELINE, DIRECTED, PEER})
        self.assertEqual({*r.CELL_CAPTURE_FUNCTIONS}, {*r.CELL_FUNCTIONS})
        self.assertEqual({*r.CELL_DIRECTED_FUNCTIONS}, {DIRECTED, PEER})
        self.assertEqual(r.array_names(BASELINE), ('input_bits', None, 'reference_bits'))
        self.assertEqual(r.array_names(DIRECTED), ('unit_input', None, 'unit_reference'))
        self.assertEqual(r.array_names(PEER), ('unit_input', None, 'unit_reference'))

    def test_frozen_identity_is_pinned(self):
        self.assertEqual(r.FIXTURES[BASELINE][:2], (HEADER, 8192))
        digest = r.FIXTURES[BASELINE][3]
        self.assertRegex(digest, r'^[0-9a-f]{64}$')
        self.assertNotEqual(digest, '0' * 64)
        self.assertEqual(m.CELL_CORPUS[BASELINE][:2], (HEADER, 8192))
        self.assertRegex(m.CELL_CORPUS[BASELINE][2], r'^[0-9a-f]{64}$')
        self.assertEqual(r.FIXTURES[BASELINE][3], m.CELL_CORPUS[BASELINE][2])

    def test_frozen_directed_unit_fixture_is_pinned(self):
        # The directed cell reuses the legitimate pre-existing unit-corpus
        # fixture: the same count/macro/SHA256 the legacy unit chain freezes.
        self.assertEqual(r.FIXTURES[DIRECTED][:3], (UNIT_HEADER, 100608, 2))
        self.assertEqual(m.CELL_CORPUS[DIRECTED][:2], (UNIT_HEADER, 100608))
        self.assertRegex(m.CELL_CORPUS[DIRECTED][2], r'^[0-9a-f]{64}$')
        self.assertEqual(r.FIXTURES[DIRECTED][3], m.CELL_CORPUS[DIRECTED][2])
        self.assertEqual(r.CELL_SPEC[DIRECTED]['count'], 'UNIT_COUNT')
        self.assertEqual(r.CELL_SPEC[DIRECTED]['sym'],
                         tuple('_ZGV%dNxv_%s' % (lmul, DIRECTED) for lmul in (1, 2, 4, 8)))
        self.assertEqual(m.CELL_CORPUS_ARRAYS[DIRECTED], ('unit_input', 'unit_reference'))
        self.assertNotIn(DIRECTED, m.CELL_CORPUS_MANIFEST)
        self.assertNotIn(DIRECTED, m.CELL_CORPUS_SEMANTICS)

    def test_frozen_peer_unit_fixture_is_pinned(self):
        # The peer cell uses the same unit-corpus contract as the directed cell:
        # UNIT_COUNT points and
        # a 2-ULP frozen reference tolerance, but its own header and SHA256.
        self.assertEqual(r.FIXTURES[PEER][:3], (LOGF_UNIT_HEADER, 100608, 2))
        self.assertEqual(r.FIXTURES[PEER][3],
                         'a4d24848f4f0b528873a012b62f93e3b9100ac5f0b58e67d8716191c8539cd04')
        self.assertEqual(m.CELL_CORPUS[PEER][:2], (LOGF_UNIT_HEADER, 100608))
        self.assertEqual(r.FIXTURES[PEER][3], m.CELL_CORPUS[PEER][2])
        self.assertEqual(r.CELL_SPEC[PEER]['count'], 'UNIT_COUNT')
        self.assertEqual(r.CELL_SPEC[PEER]['x'], 'unit_input')
        self.assertEqual(r.CELL_SPEC[PEER]['ref'], 'unit_reference')
        self.assertEqual(r.CELL_SPEC[PEER]['sym'],
                         tuple('_ZGV%dNxv_%s' % (lmul, PEER) for lmul in (1, 2, 4, 8)))
        self.assertEqual(m.CELL_CORPUS_ARRAYS[PEER], ('unit_input', 'unit_reference'))
        self.assertNotIn(PEER, m.CELL_CORPUS_MANIFEST)
        self.assertNotIn(PEER, m.CELL_CORPUS_SEMANTICS)
        self.assertEqual(m.TRUTH_SYMBOL[PEER], 'log')
        self.assertEqual(m.CELL_MPFR_SYMBOL[PEER], 'log')

    def test_truth_symbol_mapping_is_exp(self):
        self.assertEqual(m.TRUTH_SYMBOL[DIRECTED], 'exp')
        self.assertEqual(m.CELL_MPFR_SYMBOL[DIRECTED], 'exp')
        self.assertNotIn(DIRECTED, m.BINARY)
        try:
            mpfr = m.MPFR()
        except (OSError, RuntimeError) as exc:
            raise unittest.SkipTest('host MPFR unavailable: %s' % exc)
        self.assertIn(DIRECTED, mpfr.ops)
        self.assertIn('exp', mpfr.ops)
        x = 0x3F800000
        self.assertEqual(mpfr.bounds(DIRECTED, x, None, m.B32, 256),
                         mpfr.bounds('exp', x, None, m.B32, 256))

    def test_truth_symbol_mapping_is_cos(self):
        self.assertEqual(m.TRUTH_SYMBOL[BASELINE], 'cos')
        self.assertNotIn(BASELINE, m.BINARY)
        self.assertEqual(m.CELL_THRESHOLDS, (Fraction(1), Fraction(7, 2)))
        self.assertEqual(m.CELL_THRESHOLD_NAMES, ('1.0', '3.5'))
        self.assertEqual(m.CELL_SEMANTIC_MIXED, r.CELL_SEMANTIC_MIXED)
        self.assertEqual(m.CELL_SEMANTIC_IVS, r.CELL_SEMANTIC_IVS)

    def test_mpfr_binding_uses_the_registry_truth_symbol(self):
        try:
            mpfr = m.MPFR()
        except (OSError, RuntimeError) as exc:
            raise unittest.SkipTest('host MPFR unavailable: %s' % exc)
        self.assertIn(BASELINE, mpfr.ops)
        self.assertIn('cos', mpfr.ops)
        x = 0x3F000000
        self.assertEqual(mpfr.bounds(BASELINE, x, None, m.B32, 256),
                         mpfr.bounds('cos', x, None, m.B32, 256))


class CollectorCellTests(unittest.TestCase):
    def test_parse_lmuls_and_mask(self):
        self.assertEqual(r.parse_lmuls('1'), (1,))
        self.assertEqual(r.parse_lmuls(' 4 '), (4,))
        self.assertEqual(r.parse_lmuls('1,2,4,8'), (1, 2, 4, 8))
        self.assertEqual(r.parse_lmuls('8,4'), (8, 4))
        for bad in ('', '3', '0', '1,1', '1,,2', 'm4', '16', '-1'):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                r.parse_lmuls(bad)
        self.assertEqual(r.lmuls_mask((1,)), 1)
        self.assertEqual(r.lmuls_mask((2,)), 2)
        self.assertEqual(r.lmuls_mask((4,)), 4)
        self.assertEqual(r.lmuls_mask((8,)), 8)
        self.assertEqual(r.lmuls_mask((4, 8)), 12)
        self.assertEqual(r.lmuls_mask((1, 2, 4, 8)), 15)
        # The mask is exactly the LMUL_BITS value the driver consumes.
        self.assertEqual(r.cell_case_lines(BASELINE, Path('x'), [(0, 0)], (4, 8), 64)[7],
                         '#define LMUL_BITS 12u')

    def test_case_header_selects_single_lmul(self):
        pairs = [(0x3F800000, 0)] * 14
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            sha = write_corpus(directory, SANITY_XS, pairs=pairs)
            with mock.patch.dict(r.FIXTURES, {BASELINE: (HEADER, len(SANITY_XS), 0, sha)}):
                for lmuls, mask in (((1,), 1), ((4,), 4), ((8,), 8), ((2, 4, 8), 14)):
                    with self.subTest(lmuls=lmuls):
                        dest = directory / ('case-%d.h' % mask)
                        r.case_header(dest, directory, BASELINE, 3, nx_only=True, lmuls=lmuls)
                        text = dest.read_text(encoding='utf-8')
                        self.assertIn('#define LMUL_BITS %du' % mask, text)
                        self.assertIn('#define SAMPLE_COUNT 3', text)
                        self.assertIn('#define NX_ONLY 1', text)
                        self.assertIn('#define CANONICAL_VL 1', text)
                        self.assertIn('#define ORACLE_COUNT COSF_ACCURACY_COUNT', text)
                        self.assertIn('#define SEMANTIC_MIXED 1', text)
                        self.assertIn('#define SEMANTIC_IVS 4', text)
                        self.assertIn(f'_ZGV8Nxv_{BASELINE}', text)
                        self.assertIn(str(directory / HEADER), text)
                        self.assertEqual(text.count('{0x3f800000U,0x0U}'), 14)

    def test_semantics_prefers_frozen_directory(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            pairs = [(0x3F800000, 0), (0x7F800001, 0)]
            write_corpus(directory, SANITY_XS, pairs=pairs)
            chosen = r.semantic_source(directory, BASELINE)
            self.assertEqual(chosen, directory / r.CELL_SEMANTICS)
            path, parsed = r.semantics(BASELINE, chosen)
            self.assertEqual(parsed, pairs)
            with self.assertRaises(ValueError):
                r.semantics(BASELINE, directory / 'absent-semantics.h')

    def test_bad_corpus_fixture_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            sha = write_corpus(directory, SANITY_XS)
            with mock.patch.dict(r.FIXTURES, {BASELINE: (HEADER, len(SANITY_XS), 0, sha)}):
                self.assertEqual(list(r.oracle(directory, BASELINE)[0]), list(SANITY_XS))
                with mock.patch.dict(r.FIXTURES, {BASELINE: (HEADER, len(SANITY_XS), 0, 'a' * 64)}):
                    with self.assertRaises(ValueError):
                        r.oracle(directory, BASELINE)
                (directory / HEADER).write_text(corpus_header(SANITY_XS[:2]), encoding='ascii')
                with mock.patch.dict(r.FIXTURES, {BASELINE: (HEADER, len(SANITY_XS), 0, sha)}):
                    with self.assertRaises(ValueError):
                        r.oracle(directory, BASELINE)


class CollectorExpfTests(unittest.TestCase):
    """The directed cell header comes from the frozen unit corpus + legacy unit source."""

    def test_directed_case_header_uses_the_unit_corpus_names(self):
        pairs = [(0x3F800000, 0), (0x7F800001, 0)]
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            sha = write_directed_corpus(directory, (0x3F800000, 0x42B17218))
            with mock.patch.dict(r.FIXTURES, {DIRECTED: (UNIT_HEADER, 2, 2, sha)}):
                dest = directory / f'case-{DIRECTED}.h'
                r.case_header(dest, directory, DIRECTED, 1, nx_only=True, lmuls=(1, 2))
                text = dest.read_text(encoding='utf-8')
                self.assertIn('#define LMUL_BITS 3u', text)
                self.assertIn('#define SAMPLE_COUNT 1', text)
                self.assertIn('#define ORACLE_COUNT UNIT_COUNT', text)
                self.assertIn('#define ORACLE_LIMIT 2', text)
                self.assertIn('#define ORACLE_X unit_input', text)
                self.assertIn('#define ORACLE_REF unit_reference', text)
                self.assertIn(f'#define NX1 _ZGV1Nxv_{DIRECTED}', text)
                self.assertIn(f'#define NX4 _ZGV8Nxv_{DIRECTED}', text)
                self.assertNotIn('NX5', text)
                self.assertIn('#define SEMANTIC_MIXED 1', text)
                self.assertIn('#define SEMANTIC_IVS 4', text)
                self.assertIn(str(directory / UNIT_HEADER), text)
                # The frozen semantic table is the legacy unit table, not the
                # synthetic one written above: the directed cell has no corpus table.
                _, expected = r.semantics(DIRECTED)
                self.assertEqual(text.count('U,0x0U}'), len(expected))
                with self.assertRaises(ValueError):
                    r.case_header(directory / 'bad.h', directory, DIRECTED, None,
                                  nx_only=True, lmuls=(1,))

    def test_directed_semantics_come_from_the_legacy_unit_source(self):
        path, pairs = r.semantics(DIRECTED)
        self.assertEqual(path.name, 'batch01_unit.c')
        self.assertEqual(len(pairs), 25)
        self.assertIn((0x7F800000, 0), pairs)
        self.assertIn((0x7F800001, 0), pairs)
        self.assertIn((0x42B17218, 0), pairs)
        self.assertIn((0xC2CFF1B4, 0), pairs)
        self.assertTrue(all(z == 0 for _x, z in pairs))
        with tempfile.TemporaryDirectory() as temp:
            self.assertIsNone(r.semantic_source(Path(temp), DIRECTED))


class CollectorAnalysisTests(unittest.TestCase):
    """The collector binds the sampled corpus to one LMUL and reports coverage."""

    def lines(self, samples, lmul, damage=None):
        corpus = (array.array('I', SANITY_XS[:3]), None, array.array('I', SANITY_XS[:3]))
        observed = (corpus[0][:samples], None, corpus[2][:samples])
        sem = [(0, 0)] * 14
        lines = [f'RA_TLS {BASELINE} 4096 4096 4096 1 4 4',
                 f'RA_CONFIG {BASELINE} 16 {samples} 14 0']
        count = lanes = 0
        for kind, gid, n, emit, incoming, xs in r.expected_groups(
                BASELINE, 0, lmul, 16, observed, sem,
                oracle_count=3, semantic_mixed=r.CELL_SEMANTIC_MIXED,
                semantic_ivs=r.CELL_SEMANTIC_IVS, cells=True):
            payload = ''.join('%08x%08x' % (x, x) for x, _z in xs)
            lines.append('RA_GROUP 0 %d 0 0 %s %d %d %d %d %d 0 0 %s'
                         % (lmul, kind, gid, n, emit, incoming, 0, payload))
            count += 1
            lanes += emit if kind == 'C' else 0
        if damage == 'lane':
            lines.pop(2)
            count -= 1
        lines.append(f'RA_COMPLETE {BASELINE} {count} {lanes} 0')
        return lines, corpus, sem

    def analyze(self, lines, corpus, sem, lmuls, samples):
        with tempfile.TemporaryDirectory() as temp:
            uart = Path(temp) / 'uart'
            uart.write_text('\n'.join(lines) + '\n', encoding='utf-8')
            stream = io.StringIO(newline='')
            coverage = []
            with mock.patch.object(r, 'oracle', return_value=corpus), \
                    mock.patch.object(r, 'semantics', return_value=(Path('fake'), sem)), \
                    mock.patch.dict(r.FIXTURES, {BASELINE: ('x', 3, 0, 'fake')}):
                return r.analyze_function(
                    BASELINE, uart, Path(temp), csv.writer(stream),
                    csv.DictWriter(io.StringIO(), fieldnames=r.GROUP_FIELDS), [],
                    [], 4, samples=samples, nx_only=True,
                    coverage_rows=coverage, lmuls=lmuls), coverage, stream.getvalue()

    def test_single_lmul_binds_lanes_and_coverage(self):
        lines, corpus, sem = self.lines(3, 8)
        (vlenb, ncases, nvalues), coverage, written = self.analyze(
            lines, corpus, sem, (8,), 3)
        self.assertEqual(vlenb, 16)
        self.assertEqual(ncases, len(lines) - 3)
        # Every sampled point is emitted exactly once, however wide the cell is.
        self.assertEqual(nvalues, 3)
        self.assertEqual(ncases, 1 + 14 * r.CELL_SEMANTIC_IVS)
        self.assertEqual(len(coverage), 3)
        self.assertEqual({row['lmul'] for row in coverage}, {'8'})
        self.assertEqual({row['interface'] for row in coverage}, {'Nx'})
        self.assertEqual({row['status'] for row in coverage}, {'complete'})
        rows = list(csv.reader(io.StringIO(written)))
        self.assertEqual({(row[1], row[2]) for row in rows}, {('Nx', '8')})
        self.assertEqual(len(r.CELL_COVERAGE_FIELDS), 10)

    def test_missing_lane_is_rejected(self):
        lines, corpus, sem = self.lines(3, 4, damage='lane')
        with self.assertRaises(ValueError):
            self.analyze(lines, corpus, sem, (4,), 3)

    def test_lmul_scope_must_be_collected_not_assumed(self):
        lines, corpus, sem = self.lines(3, 4)
        # The plan only allows the cell LMULs the run actually recorded; asking
        # the analyzer for m8 on an m4 capture must not pass silently.
        with self.assertRaises(ValueError):
            self.analyze(lines, corpus, sem, (8,), 3)


class JudgeCorpusTests(unittest.TestCase):
    def test_corpus_pin_detects_tamper_and_truncation(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            sha = write_corpus(directory, SANITY_XS)
            with mock.patch.dict(m.CELL_CORPUS, {BASELINE: (HEADER, len(SANITY_XS), sha)}):
                loaded = m.load_cell_corpus(directory, BASELINE)
                self.assertEqual(list(loaded['x']), list(SANITY_XS))
                self.assertEqual(loaded['count'], len(SANITY_XS))
                self.assertEqual(loaded['active'], [True, True, True, False])
                self.assertEqual(loaded['kind'][3], 'inf')
                (directory / HEADER).write_text(corpus_header(SANITY_XS[:2]), encoding='ascii')
                with self.assertRaises(ValueError):
                    m.load_cell_corpus(directory, BASELINE)
            with mock.patch.dict(m.CELL_CORPUS, {BASELINE: (HEADER, len(SANITY_XS), 'b' * 64)}):
                with self.assertRaises(ValueError):
                    m.load_cell_corpus(directory, BASELINE)

    def test_manifest_must_match_header(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            sha = write_corpus(directory, SANITY_XS)
            with mock.patch.dict(m.CELL_CORPUS, {BASELINE: (HEADER, len(SANITY_XS), sha)}):
                rows = [dict(index=i, x_bits='%08x' % x, reference_bits='%08x' % x,
                             segment='synthetic',
                             expected_kind=m.ieee_kind(x, m.B32),
                             active='0' if m.ieee_kind(x, m.B32) in ('nan', 'inf') else '1',
                             source='synthetic[%d]' % i)
                        for i, x in enumerate(SANITY_XS)]
                rows[1]['x_bits'] = '12345678'
                with (directory / m.CELL_MANIFEST).open('w', newline='', encoding='utf-8') as stream:
                    writer = csv.DictWriter(stream, lineterminator='\n',
                                            fieldnames=m.CELL_MANIFEST_FIELDS)
                    writer.writeheader()
                    writer.writerows(rows)
                with self.assertRaises(ValueError):
                    m.load_cell_corpus(directory, BASELINE)

    def test_semantic_table_is_loaded_from_the_frozen_directory(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            pairs = [(0, 0), (0x80000000, 0), (0x7F800001, 0)]
            write_corpus(directory, SANITY_XS, pairs=pairs)
            path, parsed = m.load_cell_semantics(directory, BASELINE)
            self.assertEqual(parsed, pairs)
            (directory / m.CELL_SEMANTICS).write_text('#include <stdint.h>\n', encoding='utf-8')
            with self.assertRaises(ValueError):
                m.load_cell_semantics(directory, BASELINE)

    def test_directed_unit_corpus_derives_identity_without_a_manifest(self):
        # The directed cell ships no accuracy manifest: the per-index identity is derived
        # deterministically from the frozen input bits.
        xs = (0x3F800000, 0x7F800000, 0x00000000, 0x7FC00000)
        refs = (0x3F800000, 0x7F800000, 0x3F800000, 0x7FC00000)
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            sha = write_directed_corpus(directory, xs, refs)
            with mock.patch.dict(m.CELL_CORPUS, {DIRECTED: (UNIT_HEADER, len(xs), sha)}):
                loaded = m.load_cell_corpus(directory, DIRECTED)
                self.assertEqual(list(loaded['x']), list(xs))
                self.assertEqual(list(loaded['reference']), list(refs))
                self.assertEqual(loaded['segment'], ['unit-corpus'] * len(xs))
                self.assertEqual(loaded['kind'], ['normal', 'inf', 'zero', 'nan'])
                self.assertEqual(loaded['active'], [True, False, True, False])
                self.assertEqual(loaded['count'], len(xs))
            with mock.patch.dict(m.CELL_CORPUS, {DIRECTED: (UNIT_HEADER, len(xs), 'c' * 64)}):
                with self.assertRaises(ValueError):
                    m.load_cell_corpus(directory, DIRECTED)
            (directory / UNIT_HEADER).write_text(directed_corpus_header(xs[:2]), encoding='ascii')
            with mock.patch.dict(m.CELL_CORPUS, {DIRECTED: (UNIT_HEADER, len(xs), sha)}):
                with self.assertRaises(ValueError):
                    m.load_cell_corpus(directory, DIRECTED)

    def test_directed_semantics_require_an_explicit_frozen_source(self):
        pairs = [(0x00000000, 0), (0x7F800000, 0), (0x42B17218, 0)]
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            write_directed_corpus(directory, (0x3F800000,))
            with self.assertRaises(ValueError):
                m.load_cell_semantics(directory, DIRECTED)
            source = directory / 'unit-source.c'
            source.write_text(unit_semantic_source(pairs), encoding='utf-8')
            path, parsed = m.load_cell_semantics(directory, DIRECTED, source)
            self.assertEqual(path, source)
            self.assertEqual(parsed, pairs)
            source.write_text(unit_semantic_source([(0x3F800000, 0)]).replace(
                '0x3f800000U', 'not-a-number'), encoding='utf-8')
            with self.assertRaises(ValueError):
                m.load_cell_semantics(directory, DIRECTED, source)
            with self.assertRaises(ValueError):
                m.load_cell_semantics(directory, DIRECTED, directory / 'absent.c')


class JudgeLedgerTests(unittest.TestCase):
    """COMPLETE.csv is the judgement input; every field must agree with the run."""

    def record(self, **over):
        values = dict(run_role='candidate', archive_sha256='a' * 64, functions=BASELINE,
                      interfaces='Nx', lmuls='1,4', samples='64', max_instr='100000000',
                      guest_instructions='1234567', exec_status='complete',
                      observer_sha256='b' * 64, environment_sha256='c' * 64,
                      lanes_sha256='d' * 64, groups_sha256='e' * 64,
                      coverage_sha256='f' * 64)
        values.update(over)
        return values

    def load(self, values, **kwargs):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'COMPLETE.csv'
            with path.open('w', newline='', encoding='utf-8') as stream:
                writer = csv.writer(stream)
                writer.writerow(('role', 'value'))
                for role, value in values.items():
                    writer.writerow((role, value))
            options = dict(lane_sha='d' * 64, function=BASELINE, interfaces=('Nx',),
                           lmuls=(1, 4), samples=64)
            options.update(kwargs)
            return m.load_cell_complete(path, **options)

    def test_complete_round_trip(self):
        self.assertEqual(self.load(self.record())['guest_instructions'], '1234567')

    def test_complete_inconsistencies_are_rejected(self):
        # A ledger that disagrees with the judged run, or claims a run that did
        # not finish inside its instruction cap, must never reach the gate.
        cases = (
            ('lmuls', dict(lmuls=(1,)), lambda: self.record()),
            ('samples', dict(samples=128), lambda: self.record()),
            ('interfaces', dict(interfaces=('Nx', 'array')), lambda: self.record()),
            ('function', dict(function='sinf'), lambda: self.record()),
            ('lane_sha', dict(lane_sha='0' * 64), lambda: self.record()),
            ('exec_status', {}, lambda: self.record(exec_status='aborted')),
            ('guest_at_cap', {}, lambda: self.record(guest_instructions='100000000')),
            ('max_instr', {}, lambda: self.record(max_instr='not-a-number')),
            ('archive', {}, lambda: self.record(archive_sha256='nothex')),
        )
        for name, options, record in cases:
            with self.subTest(field=name), self.assertRaises(ValueError):
                self.load(record(), **options)
        truncated = self.record()
        truncated.pop('coverage_sha256')
        with self.assertRaises(ValueError):
            self.load(truncated)
        with self.assertRaises(ValueError):
            self.load(self.record(max_instr='5', guest_instructions='9'))


class JudgeStateTests(unittest.TestCase):
    """frm/errno/flags are gated per value class; an entering vl of 0 is separate."""

    SEMANTICS = ((0x7F800000, 0), (0xFF800000, 0), (0x7FC00000, 0),
                 (0x7F800001, 0), (0x3F800000, 0))

    def expect(self, bits):
        return m.cell_semantic_expect(bits)

    def test_expected_flags_and_errno_follow_the_c_contract(self):
        # cos(+-Inf) is a domain error: NV and EDOM. A signaling NaN raises NV
        # without EDOM, a quiet NaN and every finite input raise nothing.
        self.assertEqual(self.expect(0x7F800000), (True, True))
        self.assertEqual(self.expect(0xFF800000), (True, True))
        self.assertEqual(self.expect(0x7F800001), (True, False))
        self.assertEqual(self.expect(0x7FC00000), (False, False))
        self.assertEqual(self.expect(0x3F800000), (False, False))
        self.assertEqual(self.expect(0x00000001), (False, False))

    def groups(self, rows, function=BASELINE, semantics=None, mpfr=None,
               precisions=(), corpus_x=None, samples=64, total=8192):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'groups.csv.gz'
            with gzip.open(path, 'wt', newline='', encoding='utf-8') as stream:
                writer = csv.writer(stream)
                writer.writerow(m.CELL_GROUP_FIELDS + ('mask_mode',))
                writer.writerows(rows)
            counts, problems = m.load_cell_state(
                path, function, semantics or self.SEMANTICS, ('Nx',), (1,), samples,
                total, mpfr=mpfr, precisions=precisions, corpus_x=corpus_x)
            return counts, problems

    def row(self, kind, group, flags=0, errno=0, frm=0, after=0, incoming=4,
            function=BASELINE):
        return (function, 'Nx', 1, frm, kind, group, 4, 4, incoming, after, flags,
                errno, 0)

    def test_extended_arithmetic_is_not_a_state_failure(self):
        # +Inf entered with a full vl and a finite inexact input are both legal.
        # Group ids are index*4 + entering-vl state, so 3 is +Inf with vl=full.
        counts, problems = self.groups([self.row('S', 3, flags=16, errno=33),
                                        self.row('S', 19, flags=1)])
        self.assertEqual((counts['state_fail'], counts['flag_fail'], problems),
                         (0, 0, []))

    def test_domain_error_must_set_errno_and_nv(self):
        counts, problems = self.groups([self.row('S', 3, flags=16)])
        self.assertEqual(counts['state_fail'], 1)
        self.assertIn('expected EDOM', problems[0])
        counts, problems = self.groups([self.row('S', 3, flags=0, errno=33)])
        self.assertEqual(counts['flag_fail'], 1)

    def test_quiet_nan_may_not_raise(self):
        counts, _ = self.groups([self.row('S', 11, flags=16)])
        self.assertEqual(counts['flag_fail'], 1)
        counts, _ = self.groups([self.row('S', 15, flags=0)])
        self.assertEqual(counts['flag_fail'], 1)

    def test_vl_zero_probe_is_recorded_separately(self):
        # The installed Nx entries select VLMAX internally, so a vl=0 call still
        # processes lanes; that is evidence about the entering-vl contract and
        # must not be folded into the flag verdict.
        counts, problems = self.groups([self.row('S', 12, flags=16, incoming=0)])
        self.assertEqual((counts['vl_contract'], counts['flag_fail']), (1, 0))
        self.assertIn('vl=0', problems[0])

    def test_frm_must_be_restored(self):
        counts, _ = self.groups([self.row('S', 3, after=1, flags=16, errno=33)])
        self.assertEqual(counts['state_fail'], 1)

    def test_corpus_group_flags_are_evidence_only(self):
        counts, problems = self.groups([self.row('C', 0, flags=16, errno=33)])
        self.assertEqual((counts['state_fail'], counts['flag_evidence'],
                          counts['errno_evidence'], problems), (0, 1, 1, []))

    def test_semantic_lane_rows_are_skipped_not_judged(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'lanes.csv.gz'
            with gzip.open(path, 'wt', newline='', encoding='utf-8') as stream:
                writer = csv.writer(stream)
                writer.writerow(m.CELL_LANE_FIELDS)
                for index, x in enumerate(SANITY_XS[:2]):
                    writer.writerow((BASELINE, 'Nx', 1, 'C%d' % index, 0, '%08x' % x, '',
                                     '%08x' % x, '%08x' % x, 0))
                writer.writerow((BASELINE, 'Nx', 1, 'S0:0', 0, '7f800000', '', '7fc00000',
                                 '7fc00000', 0))
            lanes = m.load_cell_lanes(path, BASELINE, ('Nx',), (1,), 2, 8192)
        self.assertEqual(len(lanes), 2)
        self.assertNotIn('S0:0', {key[2] for key in lanes})


class JudgeExpfStateTests(unittest.TestCase):
    """The directed cell's aggregated fflags contract per value class; errno stays untouched."""

    SEMANTICS = ((0x00000000, 0), (0x80000000, 0), (0x3F800000, 0),
                 (0x7F800000, 0), (0xFF800000, 0), (0x7FC00000, 0),
                 (0x7F800001, 0), (0x42B17218, 0), (0xC2CFF1B4, 0),
                 (0x3F000000, 0))
    FLAGS = (0, 0, 1, 0, 0, 0, 16, 5, 3, 1)

    @classmethod
    def setUpClass(cls):
        try:
            cls.mpfr = m.MPFR()
        except (OSError, RuntimeError) as exc:
            raise unittest.SkipTest('host MPFR unavailable: %s' % exc)

    def groups(self, rows, semantics=None, corpus_x=None, samples=64, total=8192):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'groups.csv.gz'
            with gzip.open(path, 'wt', newline='', encoding='utf-8') as stream:
                writer = csv.writer(stream)
                writer.writerow(m.CELL_GROUP_FIELDS + ('mask_mode',))
                writer.writerows(rows)
            return m.load_cell_state(path, DIRECTED, semantics or self.SEMANTICS,
                                     ('Nx',), (1,), samples, total, mpfr=self.mpfr,
                                     precisions=(512, 1024), corpus_x=corpus_x)

    def row(self, group, flags=0, errno=0, frm=0, after=0, incoming=4):
        return (DIRECTED, 'Nx', 1, frm, 'S', group, 4, 4, incoming, after, flags,
                errno, 0)

    def test_each_value_class_raises_exactly_its_required_flags(self):
        rows = [self.row(index * 4 + 3, flags=flags)
                for index, flags in enumerate(self.FLAGS)]
        counts, problems = self.groups(rows)
        self.assertEqual((counts['state_fail'], counts['flag_fail'],
                          counts['flag_unresolved'], problems), (0, 0, 0, []))

    def test_range_exception_flags_are_mandatory(self):
        # Overflow without OF|NX, and a tiny result without UF|NX, must fail.
        counts, _ = self.groups([self.row(7 * 4 + 3, flags=1)])
        self.assertEqual(counts['flag_fail'], 1)
        counts, _ = self.groups([self.row(8 * 4 + 3, flags=0)])
        self.assertEqual(counts['flag_fail'], 1)
        counts, _ = self.groups([self.row(8 * 4 + 3, flags=1)])
        self.assertEqual(counts['flag_fail'], 1)

    def test_nan_inputs_follow_the_quiet_signaling_rule(self):
        counts, _ = self.groups([self.row(5 * 4 + 3, flags=16)])
        self.assertEqual(counts['flag_fail'], 1)       # qNaN must not raise NV
        counts, _ = self.groups([self.row(6 * 4 + 3, flags=0)])
        self.assertEqual(counts['flag_fail'], 1)       # sNaN must raise NV
        counts, _ = self.groups([self.row(6 * 4 + 3, flags=16)])
        self.assertEqual(counts['flag_fail'], 0)

    def test_vector_entry_must_not_touch_errno(self):
        counts, problems = self.groups([self.row(2 * 4 + 3, flags=1, errno=33)])
        self.assertEqual(counts['state_fail'], 1)
        self.assertIn('expected 0', problems[0])

    def test_directed_expectation_never_asks_for_a_domain_error(self):
        for bits in (0x7F800000, 0xFF800000, 0x42B17218, 0xC2CFF1B4):
            with self.subTest(bits=bits):
                self.assertEqual(m.cell_semantic_expect(bits, DIRECTED), (False, False))
        self.assertEqual(m.cell_semantic_expect(0x7F800001, DIRECTED), (True, False))
        self.assertEqual(m.cell_semantic_expect(0x7FC00000, DIRECTED), (False, False))


    def test_directed_vl_zero_still_requires_the_full_group_flags(self):
        # The Nx entry selects VLMAX internally, so even entering with vl=0 the
        # broadcast group must raise exactly the input's flag class and leave
        # errno untouched. It must not be downgraded to the baseline cell's vl=0 evidence.
        counts, problems = self.groups([self.row(0, flags=0, incoming=0)])
        self.assertEqual((counts['state_fail'], counts['flag_fail'],
                          counts['vl_contract'], problems), (0, 0, 0, []))
        counts, problems = self.groups([self.row(0, flags=1, incoming=0)])
        self.assertEqual((counts['flag_fail'], counts['vl_contract']), (1, 0))
        self.assertIn('expected 0', problems[0])
        counts, problems = self.groups([self.row(0, flags=0, errno=33, incoming=0)])
        self.assertEqual(counts['state_fail'], 1)
        self.assertIn('expected 0', problems[0])

    def corpus_row(self, group, n, emitted, flags, errno=0, after=0):
        return (DIRECTED, 'Nx', 1, 0, 'C', group, n, emitted, 4, after, flags,
                errno, 0)

    def test_directed_corpus_flags_use_all_n_lanes_including_padding(self):
        # samples=5 maps frozen indices 0,1,3,4,6.  The last group starts at
        # sample 3 and has n=4 lanes, so lanes 4..6 are the replicated padding
        # sample; the expected fflags word must OR every one of the n lanes.
        corpus = (0x3F800000, 0x7F800001, 0x00000000, 0x42B17218,
                  0x7FC00000, 0x00000000, 0x3F800000, 0x7F800001)
        required = lambda x: m._cell_required_flags(self.mpfr, x, (512, 1024))
        first = required(corpus[0]) | required(corpus[1]) | required(corpus[3]) | required(corpus[4])
        last = required(corpus[4]) | required(corpus[6])
        rows = [self.corpus_row(0, 4, 4, first), self.corpus_row(3, 4, 2, last)]
        semantics = ((0x3F800000, 0),)
        counts, problems = self.groups(rows, semantics=semantics,
                                       corpus_x=corpus, samples=5, total=8)
        self.assertEqual((counts['state_fail'], counts['flag_fail'],
                          counts['flag_unresolved'], problems), (0, 0, 0, []))

    def test_directed_corpus_rejects_fake_nv_errno_and_padding_mismatch(self):
        corpus = (0x3F800000, 0x42B17218, 0x00000000, 0x00000000,
                  0x3F800000, 0x00000000, 0x3F800000, 0x00000000)
        required = lambda x: m._cell_required_flags(self.mpfr, x, (512, 1024))
        first = required(corpus[0]) | required(corpus[1])
        last = required(corpus[4]) | required(corpus[6])
        semantics = ((0x3F800000, 0),)
        args = dict(semantics=semantics, corpus_x=corpus, samples=5, total=8)
        counts, _ = self.groups([self.corpus_row(0, 4, 4, first | 16),
                                 self.corpus_row(3, 4, 2, last)], **args)
        self.assertEqual(counts['flag_fail'], 1)
        counts, _ = self.groups([self.corpus_row(0, 4, 4, first),
                                 self.corpus_row(3, 4, 2, last, errno=33)], **args)
        self.assertEqual(counts['state_fail'], 1)
        counts, _ = self.groups([self.corpus_row(0, 4, 4, first),
                                 self.corpus_row(3, 4, 1, last)], **args)
        self.assertEqual(counts['state_fail'], 1)

class JudgeGroupsDigestTests(unittest.TestCase):
    """--groups must be the exact file whose digest the capture registered."""

    def test_registered_digest_binds_the_groups_file(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'groups.csv.gz'
            path.write_bytes(b'groups-one')
            digest = hashlib.sha256(b'groups-one').hexdigest()
            self.assertEqual(m.check_cell_groups_digest(
                {'groups_sha256': digest}, path), digest)
            path.write_bytes(b'groups-two')
            with self.assertRaises(ValueError):
                m.check_cell_groups_digest({'groups_sha256': digest}, path)
            with self.assertRaises(ValueError):
                m.check_cell_groups_digest({}, path)


class JudgeDualThresholdTests(unittest.TestCase):
    """Both thresholds are judged from the same captured lanes."""

    @classmethod
    def setUpClass(cls):
        try:
            cls.mpfr = m.MPFR()
        except (OSError, RuntimeError) as exc:
            raise unittest.SkipTest('host MPFR unavailable: %s' % exc)

    def reference(self, x_bits):
        bounds, _signs, status = self.mpfr.bounds(BASELINE, x_bits, None, m.B32, 256)
        if status != 'ok':
            raise unittest.SkipTest('MPFR could not enclose the test point: %s' % status)
        return m.round_rne_bits((bounds[0] + bounds[1]) / 2, m.B32)

    def corpus(self, xs):
        kinds = [m.ieee_kind(x, m.B32) for x in xs]
        return {'x': array.array('I', xs), 'reference': array.array('I', xs),
                'segment': ['synthetic'] * len(xs), 'kind': kinds,
                'active': [kind in ('normal', 'subnormal', 'zero') for kind in kinds],
                'count': len(xs), 'sha256': 'f' * 64}

    def lanes(self, xs, ys, lmul):
        return {('Nx', lmul, index): (x, y) for index, (x, y) in enumerate(zip(xs, ys))}

    def test_two_ulp_error_fails_one_and_passes_three_and_half(self):
        exact = self.reference(0x3F800000)
        two_ulp = exact + 2
        xs = (0x3F800000, 0x7F800000)          # cos(1) and +inf
        ys = (two_ulp, 0x7FC00000)
        summary, per_sample = m.cell_gate(
            self.corpus(xs), [], self.lanes(xs, ys, 1), BASELINE, ('Nx',), (1,), 2,
            self.mpfr, (512, 1024))
        self.assertEqual(len(summary), 1)
        cell = summary[0]
        self.assertEqual(cell['samples'], 2)
        self.assertEqual(cell['active'], 1)
        self.assertEqual(cell['inactive'], 1)
        self.assertEqual(cell['fail_1_0'], 1)
        self.assertEqual(cell['fail_3_5'], 0)
        # The +inf sample passes both tiers semantically; the 2-ULP sample only
        # clears 3.5.
        self.assertEqual(cell['pass_3_5'], 2)
        self.assertEqual(cell['pass_1_0'], 1)
        self.assertEqual(cell['verdict'], 'fail')
        # Both columns are numeric and come from the same upper bound.
        for field in ('ulp_1_0', 'ulp_3_5'):
            self.assertRegex(cell[field], r'^\d+\.\d{6}$')
        self.assertEqual(cell['ulp_1_0'], cell['ulp_3_5'])
        self.assertGreater(float(cell['ulp_1_0']), 1.0)
        self.assertLess(float(cell['ulp_1_0']), 3.5)
        judged = {(row['sample_id']): row for row in per_sample}
        self.assertEqual(judged['C0']['verdict_1_0'], 'fail')
        self.assertEqual(judged['C0']['verdict_3_5'], 'pass')
        self.assertEqual(judged['C1']['verdict_1_0'], 'pass')
        self.assertEqual(judged['C1']['verdict_3_5'], 'pass')

    def test_exact_result_passes_both_thresholds(self):
        xs = (0x00000000, 0x80000000, 0x3F800000)
        ys = (0x3F800000, 0x3F800000, self.reference(0x3F800000))
        summary, _per = m.cell_gate(self.corpus(xs), [], self.lanes(xs, ys, 8), BASELINE,
                                    ('Nx',), (8,), 3, self.mpfr, (256, 512))
        cell = summary[0]
        self.assertEqual((cell['pass_1_0'], cell['fail_1_0']), (3, 0))
        self.assertEqual((cell['pass_3_5'], cell['fail_3_5']), (3, 0))
        self.assertEqual(cell['verdict'], 'pass')
        self.assertEqual(cell['lmul'], '8')

    def test_directed_overflow_and_tiny_results_are_judged_semantically(self):
        # The directed cell's overflow (+Inf) and far-underflow (+0) classes have no numeric
        # truth at the target scale; both thresholds judge them semantically.
        xs = (0x42B17218, 0xC2CFF1B4, 0x3F800000)
        ys = (0x7F800000, 0x00000001, self.reference_exp(0x3F800000))
        summary, _per = m.cell_gate(self.corpus(xs), [], self.lanes(xs, ys, 1),
                                    DIRECTED, ('Nx',), (1,), 3, self.mpfr, (512, 1024))
        cell = summary[0]
        self.assertEqual((cell['pass_1_0'], cell['pass_3_5']), (3, 3))
        self.assertEqual(cell['verdict'], 'pass')
        wrong = (0x7F7FFFFF, 0x7F7FFFFF, self.reference_exp(0x3F800000))
        summary, _per = m.cell_gate(self.corpus(xs), [], self.lanes(xs, wrong, 1),
                                    DIRECTED, ('Nx',), (1,), 3, self.mpfr, (512, 1024))
        self.assertEqual(summary[0]['fail_1_0'], 2)
        self.assertEqual(summary[0]['verdict'], 'fail')

    def reference_exp(self, x_bits):
        bounds, _signs, status = self.mpfr.bounds(DIRECTED, x_bits, None, m.B32, 512)
        if status != 'ok':
            raise unittest.SkipTest('MPFR could not enclose the test point: %s' % status)
        return m.round_rne_bits((bounds[0] + bounds[1]) / 2, m.B32)

    def test_evidence_writes_the_gate_four_piece(self):
        xs = (0x3F800000,)
        ys = (self.reference(0x3F800000),)
        summary, _per = m.cell_gate(self.corpus(xs), [], self.lanes(xs, ys, 4), BASELINE,
                                    ('Nx',), (4,), 1, self.mpfr, (256, 512))
        complete = {'archive_sha256': 'a' * 64, 'observer_sha256': 'b' * 64,
                    'environment_sha256': 'c' * 64, 'guest_instructions': '9',
                    'max_instr': '10', 'exec_status': 'complete'}
        with tempfile.TemporaryDirectory() as temp:
            target = Path(temp) / 'out'
            identity = m.cell_evidence(target, summary, complete, 'd' * 64,
                                       'libmvec-installed-gcc16.1.0-kmhv3', 'numpy-bf16',
                                       'default', 'python3 -B script/accuracy/mpfr_accuracy.py')
            self.assertEqual(sorted(p.name for p in target.iterdir()),
                             ['SHA256SUMS', 'command.txt', 'identity.txt', 'summary.tsv'])
            self.assertRegex(identity, r'^[^@]+@[0-9a-f]{64}@[^@]+@[^@]+@vlen128$')
            with (target / 'summary.tsv').open(encoding='utf-8') as stream:
                rows = list(csv.DictReader(stream, delimiter='\t'))
            self.assertEqual(len(rows), 1)
            self.assertEqual(tuple(rows[0].keys()), m.CELL_SUMMARY_FIELDS)
            for column in ('ulp_1_0', 'ulp_3_5'):
                float(rows[0][column])
            sums = (target / 'SHA256SUMS').read_text(encoding='utf-8').split()
            self.assertEqual(len(sums), 6)
            for name in ('summary.tsv', 'identity.txt', 'command.txt'):
                self.assertEqual(
                    hashlib.sha256((target / name).read_bytes()).hexdigest(),
                    sums[sums.index(name) - 1])
            with self.assertRaises(ValueError):
                m.cell_evidence(target, summary, complete, 'd' * 64, 's', 'r', 'd', 'c')


class CellEvidenceIdentityTests(unittest.TestCase):
    """identity.txt carries the environment identity, the archive hash stays in ELF_SHA256."""

    ENV = ('gcc-16.1.0-kmhv3-ver1-9d5f6f5a4864@'
           '7b51c39dac81aee38cddb9c6b7acc4a382ad18e6371c3a784b89ca7a41cb91fd@'
           'riscv64-nemu-interpreter-so-fixvfredusum@'
           'xiangshan_DDR4_8Gb_x8_3200_2ch_xmp@vlen128')
    # Mirrors IDENTITY_RE in script/accept-stage1/accept_stage1_accuracy.py:31.
    GATE_IDENTITY_RE = r'^[^@]+@(?:[0-9a-fA-F]{40}|[0-9a-fA-F]{64})@[^@]+@[^@]+@vlen128$'
    ARCHIVE = 'a' * 64
    COMPLETE = {'archive_sha256': 'a' * 64, 'observer_sha256': 'b' * 64,
                'environment_sha256': 'c' * 64, 'guest_instructions': '9',
                'max_instr': '10', 'exec_status': 'complete'}

    def summary(self, samples=2):
        return [dict(function=BASELINE, interface='Nx', lmul='1', mask='unmasked',
                     samples=str(samples), active='1', inactive='1', state='pass',
                     pass_1_0='2', fail_1_0='0', unresolved_1_0='0', ulp_1_0='0.500000',
                     pass_3_5='2', fail_3_5='0', unresolved_3_5='0', ulp_3_5='0.500000',
                     verdict='pass')]

    def write(self, target, source='glibc', identity=None, refmodel='numpy-bf16',
              dram='default'):
        return m.cell_evidence(target, self.summary(), self.COMPLETE, 'd' * 64,
                               source, refmodel, dram,
                               'python3 -B script/accuracy/mpfr_accuracy.py', identity=identity)

    def lines(self, target):
        return (target / 'identity.txt').read_text(encoding='utf-8').splitlines()

    def test_environment_identity_is_the_first_line_verbatim(self):
        with tempfile.TemporaryDirectory() as temp:
            target = Path(temp) / 'm2-vla-nomask'
            first = self.write(target, identity=self.ENV)
            self.assertEqual(first, self.ENV)
            self.assertEqual(self.lines(target)[0], self.ENV)
            self.assertRegex(self.lines(target)[0], self.GATE_IDENTITY_RE)

    def test_archive_hash_moves_to_the_elf_line(self):
        with tempfile.TemporaryDirectory() as temp:
            target = Path(temp) / 'm2-vla-nomask'
            self.write(target, identity=self.ENV)
            keys = {}
            for line in self.lines(target)[1:]:
                key, _, value = line.partition(': ')
                keys[key] = value
            self.assertEqual(keys['ELF_SHA256'], self.ARCHIVE)
            self.assertEqual(keys['archive_sha256'], self.ARCHIVE)
            self.assertEqual(keys['EMU_SHA256'], self.ENV.split('@')[1])
            self.assertEqual(keys['SDK'], self.ENV.split('@')[0])
            self.assertEqual(keys['REFMODEL'], self.ENV.split('@')[2])
            self.assertEqual(keys['DRAM'], self.ENV.split('@')[3])
            self.assertEqual(keys['VLEN'], 'vlen128')
            # The run's own hashes are untouched by the identity override.
            self.assertEqual(keys['observer_sha256'], 'b' * 64)
            self.assertEqual(keys['lanes_sha256'], 'd' * 64)
            self.assertEqual(keys['guest_instructions'], '9')

    def test_two_sources_share_one_environment_identity(self):
        # The gate rejects MIXED_IDENTITY, so nine sources of one cell must write
        # byte-identical first lines no matter which archive each source used.
        with tempfile.TemporaryDirectory() as temp:
            shared = Path(temp) / 'shared'
            other = Path(temp) / 'other'
            self.write(shared / 'glibc', source='glibc', identity=self.ENV)
            self.write(shared / 'sleef', source='sleef', identity=self.ENV)
            self.write(other / 'glibc', source='glibc', identity=self.ENV.replace(
                'xiangshan_DDR4_8Gb_x8_3200_2ch_xmp', 'DRAM=other'))
            glibc = self.lines(shared / 'glibc')[0]
            sleef = self.lines(shared / 'sleef')[0]
            changed = self.lines(other / 'glibc')[0]
            self.assertEqual(glibc, sleef)
            self.assertEqual(glibc, self.ENV)
            self.assertNotEqual(glibc, changed)
            self.assertRegex(changed, self.GATE_IDENTITY_RE)

    def test_default_identity_keeps_the_historical_layout(self):
        with tempfile.TemporaryDirectory() as temp:
            target = Path(temp) / 'legacy'
            first = self.write(target, source='glibc', refmodel='nemu+mpfr',
                               dram='nodram')
            parts = first.split('@')
            self.assertEqual(len(parts), 5)
            self.assertEqual(parts[0], 'glibc')
            self.assertEqual(parts[1], self.ARCHIVE)
            self.assertEqual((parts[2], parts[3], parts[4]), ('nemu+mpfr', 'nodram', 'vlen128'))
            self.assertNotIn('ELF_SHA256', (target / 'identity.txt').read_text(encoding='utf-8'))

    def test_bad_identities_are_rejected(self):
        cases = ('',
                 'gcc-16.1@' + 'a' * 64 + '@ref@dram',                    # four segments
                 'gcc-16.1@' + 'a' * 63 + '@ref@dram@vlen128',            # short SHA
                 'gcc-16.1@' + 'z' * 64 + '@ref@dram@vlen128',            # not hex
                 'gcc-16.1@' + 'a' * 64 + '@ref@dram@vlen256',            # wrong VLEN
                 'gcc-16.1@' + 'a' * 64 + '@ref@dram@vlen128@extra')      # six segments
        for identity in cases:
            with self.subTest(identity=identity):
                with self.assertRaises(ValueError):
                    m.parse_cell_identity(identity)

    def test_cli_rejects_an_identity_that_disagrees_with_the_segments(self):
        with tempfile.TemporaryDirectory() as temp:
            base = ['--cell-gate', 'lanes.csv.gz', '--complete', 'COMPLETE.csv',
                    '--oracle-dir', temp, '--lmuls', '1', '--samples', '2',
                    '--out-dir', str(Path(temp) / 'judge'),
                    '--evidence-dir', str(Path(temp) / 'evidence'),
                    '--identity', self.ENV]
            stream = io.StringIO()
            with contextlib.redirect_stderr(stream):
                code = m.cell_main(base + ['--refmodel', 'numpy-bf16'])
            self.assertEqual(code, 1)
            self.assertIn('disagrees with the identity', stream.getvalue())
            stream = io.StringIO()
            with contextlib.redirect_stderr(stream):
                code = m.cell_main(base + ['--dram', 'DRAM=other'])
            self.assertEqual(code, 1)
            self.assertIn('disagrees with the identity', stream.getvalue())


if __name__ == '__main__':
    unittest.main()


class DirectedHardGateTests(unittest.TestCase):
    """Directed cell hard gate: fixed guest contract, state vs math tiers."""

    def setUp(self):
        try:
            self.mpfr = m.MPFR()
        except (OSError, RuntimeError) as exc:
            raise unittest.SkipTest('host MPFR unavailable: %s' % exc)
        self.precisions = (512, 1024, 2048)

    def row(self, tag, xs, ys, flags, errno=89, preset=24, lmul=1, case_id=0):
        payload = ''.join('%08x%08x' % (x, y) for x, y in zip(xs, ys))
        return dict(function=DIRECTED, interface='Nx', lmul=str(lmul), tag=tag,
                    case_id=str(case_id), n=str(len(xs)), incoming_vl=str(len(xs)),
                    flags=str(flags), errno=str(errno), preset=str(preset),
                    payload=payload)

    def write_table(self, rows, directory):
        path = Path(directory) / 'directed.csv'
        with path.open('w', newline='', encoding='utf-8') as stream:
            writer = csv.DictWriter(stream, fieldnames=m.CELL_DIRECTED_FIELDS,
                                    lineterminator='\n')
            writer.writeheader()
            for row in rows:
                writer.writerow(row)
        return path

    def expected_y(self, x):
        if x & 0x7F800000 == 0x7F800000:
            if x & 0x007FFFFF == 0:
                return 0x7F800000 if not (x >> 31) else 0x00000000
            return 0x7FC00000
        if x & 0x7FFFFFFF == 0:
            return 0x3F800000
        required = m._cell_required_flags(self.mpfr, x, self.precisions)
        if required is not None and required & m.EXP_FLAG_OF:
            return 0x7F800000
        bounds, _signs, status = self.mpfr.bounds(DIRECTED, x, None, m.B32, 512)
        self.assertEqual(status, 'ok')
        return m.round_rne_bits(bounds[0], m.B32)

    def full_rows(self, lmul=1):
        _n, cases = m.directed_contract_cases(lmul)
        rows = []
        for case_id, (tag, xs) in enumerate(cases):
            ys = [self.expected_y(x) for x in xs]
            flags = 24
            for x in xs:
                required = m._cell_required_flags(self.mpfr, x, self.precisions)
                self.assertIsNotNone(required, hex(x))
                flags |= required
            rows.append(self.row(tag, xs, ys, flags, lmul=lmul, case_id=case_id))
        return rows

    def load_rows(self, rows, directory):
        return m.load_cell_directed(self.write_table(rows, directory))

    def test_contract_tables_match_guest_and_each_other(self):
        self.assertEqual(r.CELL_DIRECTED_NAMED, m.CELL_DIRECTED_NAMED)
        self.assertEqual(len(m.CELL_DIRECTED_NAMED), 28)
        # 具名表必须与 guest 的 directed_named[] 完全一致（位型与顺序）。
        source = Path(__file__).resolve().parents[2] / 'tests/accuracy/rounding_accuracy.c'
        text = source.read_text(encoding='utf-8')
        body = text[text.index('static const directed_named_t directed_named[]={'):]
        body = body[:body.index('};')]
        entries = tuple((tag, int(bits, 16)) for tag, bits in re.findall(
            r'\{"([a-z0-9_]+)",UINT32_C\(0x([0-9a-fA-F]+)\)\}', body))
        self.assertEqual(entries, m.CELL_DIRECTED_NAMED)
        contract = dict((tag, bits) for tag, bits in m.CELL_DIRECTED_NAMED)
        self.assertEqual(contract['exp_min_normal_hi'], 0xC2AEAC4F)
        self.assertEqual(contract['exp_min_normal_lo'], 0xC2AEAC50)
        self.assertEqual(contract['exp_uf_zero'], 0xC2CFF1B5)

    def test_min_normal_output_and_final_underflow_bits(self):
        # 契约 §2 的最小正规输出过渡和向零过渡；真值类别由 MPFR 决定。
        cases = {
            0xC2AEAC4F: (0x00800026, m.EXP_FLAG_NX),
            0xC2AEAC50: (0x007FFFE6, m.EXP_FLAG_UF | m.EXP_FLAG_NX),
            0xC2CFF1B4: (0x00000001, m.EXP_FLAG_UF | m.EXP_FLAG_NX),
            0xC2CFF1B5: (0x00000000, m.EXP_FLAG_UF | m.EXP_FLAG_NX),
        }
        for x, (y, required) in cases.items():
            self.assertEqual(self.expected_y(x), y, hex(x))
            self.assertEqual(m._cell_required_flags(self.mpfr, x, self.precisions),
                             required, hex(x))

    def test_judge_accepts_the_full_fixed_contract_for_each_lmul(self):
        for lmul in (1, 2, 4, 8):
            rows = self.full_rows(lmul)
            with tempfile.TemporaryDirectory() as temp:
                loaded = self.load_rows(rows, temp)
            status, counters, _rows, _lanes, tiers = m.judge_directed(
                loaded, DIRECTED, self.mpfr, self.precisions, lmuls=(lmul,))
            self.assertEqual(status, 'pass', (lmul, counters))
            self.assertEqual(counters['hard_fail'], 0)
            self.assertEqual(counters['flag_fail'], 0)
            self.assertEqual(counters['errno_fail'], 0)
            self.assertEqual(counters['lanes'], 4 * lmul * len(rows))
            self.assertTrue(all(tier['fail'] == 0 and tier['unresolved'] == 0
                                for tier in tiers[lmul].values()))

    def test_contract_rejects_tag_bit_and_mixed_order_deviations(self):
        base = self.full_rows(1)
        with tempfile.TemporaryDirectory() as temp:
            loaded = self.load_rows(base, temp)

        def reject(rows):
            with self.assertRaises(ValueError):
                m.judge_directed(rows, DIRECTED, self.mpfr, self.precisions, lmuls=(1,))

        rows = [dict(row) for row in loaded]
        rows[0]['tag'] = 'bogus'
        reject(rows)
        rows = [dict(row) for row in loaded]
        one = next(i for i, row in enumerate(rows) if row['tag'] == 'one')
        rows[one]['x_bits'] = [0] * rows[one]['n']
        reject(rows)
        rows = [dict(row) for row in loaded]
        mixed = next(i for i, row in enumerate(rows) if row['tag'] == 'mixed_named')
        rows[mixed]['x_bits'] = list(reversed(rows[mixed]['x_bits']))
        reject(rows)
        rows = [dict(row) for row in loaded]
        rows[0]['n'] = rows[0]['incoming_vl'] = 3
        reject(rows)
        rows = [dict(row) for row in loaded if row['tag'] != 'mixed_named_reverse']
        reject(rows)

    def test_one_ulp_miss_is_not_a_state_or_3_5_failure(self):
        rows = self.full_rows(1)
        one = next(row for row in rows if row['tag'] == 'one')
        payload = one['payload']
        # 把 exp(1) 的 1 ULP 精度内结果抬高 2 ULP；输入位型/flag 不变。
        y = int(payload[8:16], 16) + 2
        one['payload'] = payload[:8] + ('%08x' % y) + payload[16:]
        with tempfile.TemporaryDirectory() as temp:
            loaded = self.load_rows(rows, temp)
        status, counters, _rows, _lanes, tiers = m.judge_directed(
            loaded, DIRECTED, self.mpfr, self.precisions, lmuls=(1,))
        self.assertEqual(status, 'pass', counters)
        self.assertEqual(counters['hard_fail'], 0)
        self.assertEqual(counters['semantic_fail'], 0)
        self.assertGreater(tiers[1]['1.0']['fail'], 0)
        self.assertEqual(tiers[1]['3.5']['fail'], 0)
        self.assertEqual(tiers[1]['3.5']['unresolved'], 0)

    def test_summary_merge_keeps_the_tiers_independent(self):
        summary = [dict(function=DIRECTED, interface='Nx', lmul='1', mask='unmasked',
                        samples='4', active='4', inactive='0', state='pass',
                        pass_1_0='4', fail_1_0='0', unresolved_1_0='0',
                        ulp_1_0='0.500000', pass_3_5='4', fail_3_5='0',
                        unresolved_3_5='0', ulp_3_5='0.500000', verdict='pass')
                   for _ in range(1)]
        tiers = {1: {'1.0': dict(pass_=3, fail=1, unresolved=0, max_ulp=2.0),
                     '3.5': dict(pass_=4, fail=0, unresolved=0, max_ulp=2.0)}}
        m.merge_directed_summary(summary, tiers)
        row = summary[0]
        self.assertEqual((row['directed_pass_1_0'], row['directed_fail_1_0'],
                          row['directed_ulp_1_0']), (3, 1, '2.000000'))
        self.assertEqual((row['directed_pass_3_5'], row['directed_fail_3_5']), (4, 0))
        self.assertEqual(row['verdict'], 'fail')
        tiers[1]['1.0'] = dict(pass_=4, fail=0, unresolved=0, max_ulp=1.0)
        m.merge_directed_summary(summary, tiers)
        self.assertEqual(row['verdict'], 'pass')

    def test_threshold_neighbours_follow_truth_not_spelling(self):
        cases = {
            0x42B17217: m.EXP_FLAG_NX,
            0x42B17218: m.EXP_FLAG_OF | m.EXP_FLAG_NX,
            0x43000000: m.EXP_FLAG_OF | m.EXP_FLAG_NX,
            0xC3000000: m.EXP_FLAG_UF | m.EXP_FLAG_NX,
        }
        rows = []
        for lane, (x, required) in enumerate(cases.items()):
            self.assertEqual(m._cell_required_flags(self.mpfr, x, self.precisions),
                             required, hex(x))
            rows.append(self.row('threshold_%d' % lane, [x], [self.expected_y(x)],
                                 24 | required, case_id=lane))
        with tempfile.TemporaryDirectory() as temp:
            loaded = self.load_rows(rows, temp)
        status, counters, _rows, _lanes, _tiers = m.judge_directed(
            loaded, DIRECTED, self.mpfr, self.precisions)
        self.assertEqual(status, 'pass', (counters,))
        self.assertEqual((counters['flag_fail'], counters['hard_fail']), (0, 0))

    def test_wrong_flag_on_threshold_neighbour_fails(self):
        x = 0x42B17217
        row = self.row('wrong_neighbour', [x], [self.expected_y(x)],
                       24 | m.EXP_FLAG_OF | m.EXP_FLAG_NX)
        with tempfile.TemporaryDirectory() as temp:
            loaded = self.load_rows([row], temp)
        status, counters, _rows, _lanes, _tiers = m.judge_directed(
            loaded, DIRECTED, self.mpfr, self.precisions)
        self.assertEqual(status, 'fail')
        self.assertGreater(counters['flag_fail'], 0)

    def test_judge_rejects_flag_errno_and_value_failures(self):
        rows = self.full_rows(1)
        one = next(row for row in rows if row['tag'] == 'one')
        with tempfile.TemporaryDirectory() as temp:
            loaded = self.load_rows([one], temp)
        for field, value, counter in (('flags', '24', 'flag_fail'),
                                      ('errno', '0', 'errno_fail')):
            row = dict(loaded[0])
            row[field] = int(value)
            status, counters, _rows, _lanes, _tiers = m.judge_directed(
                [row], DIRECTED, self.mpfr, self.precisions)
            self.assertEqual(status, 'fail')
            self.assertGreater(counters[counter], 0)
        row = dict(loaded[0])
        row['y_bits'] = [0x40000000] + row['y_bits'][1:]
        status, counters, _rows, _lanes, tiers = m.judge_directed(
            [row], DIRECTED, self.mpfr, self.precisions)
        self.assertEqual(status, 'pass')
        self.assertEqual(counters['hard_fail'], 0)
        self.assertGreater(tiers[1]['1.0']['fail'], 0)

    def test_load_rejects_old_or_malformed_tables(self):
        good = self.full_rows(1)[0]
        variants = {
            'preset': dict(good, preset='0'),
            'payload': dict(good, payload=good['payload'][:-2]),
            'lmul': dict(good, lmul='3'),
            'function': dict(good, function=BASELINE),
        }
        for name, row in variants.items():
            with self.subTest(name=name), tempfile.TemporaryDirectory() as temp:
                with self.assertRaises(ValueError):
                    m.load_cell_directed(self.write_table([row], temp))
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'directed.csv'
            path.write_text(','.join(m.CELL_DIRECTED_FIELDS) + '\n', encoding='utf-8')
            with self.assertRaises(ValueError):
                m.load_cell_directed(path)

    def test_judge_rejects_incomplete_contract_table(self):
        rows = self.full_rows(1)[:-1]
        with tempfile.TemporaryDirectory() as temp:
            loaded = self.load_rows(rows, temp)
        with self.assertRaises(ValueError):
            m.judge_directed(loaded, DIRECTED, self.mpfr, self.precisions, lmuls=(1,))

    def test_judge_rejects_non_directed(self):
        with self.assertRaises(ValueError):
            m.judge_directed([], BASELINE, self.mpfr, self.precisions)


class LogfDirectedJudgeTests(unittest.TestCase):
    """The judge accepts peer rows and uses the closed-form peer flag mask."""

    def row(self, tag, case_id, x_bits, y_bits, flags, n=4):
        return dict(function=PEER, interface='Nx', lmul='1', tag=tag,
                    case_id=case_id, n=n, incoming_vl=n, flags=flags,
                    errno=89, preset=24,
                    x_bits=[x_bits] * n, y_bits=[y_bits] * n)

    def test_exact_one_and_negative_finite_pass(self):
        # log(1) = +0 raises nothing; log(-1) = qNaN raises NV.
        rows = [self.row('one', 0, 0x3F800000, 0x00000000, 24),
                self.row('neg_one', 1, 0xBF800000, 0x7FC00000, 24 | 16)]
        status, counters, row_results, lanes, _tiers = m.judge_directed(
            rows, PEER, None, ())
        self.assertEqual(status, 'pass')
        self.assertEqual(counters['hard_fail'], 0)
        self.assertEqual([row['verdict'] for row in row_results], ['pass', 'pass'])
        self.assertEqual({lane['semantic'] for lane in lanes}, {'pass'})
        self.assertEqual(len(lanes), 8)  # two rows x four broadcast lanes

    def test_wrong_flags_and_wrong_output_fail(self):
        # DZ (8) is already part of the NV|DZ preset, so the extra NX bit is
        # what makes the exact log(1) row deviate; the negative row is missing
        # NV and returns a wrong finite value.
        rows = [self.row('one', 0, 0x3F800000, 0x00000000, 24 | 1),
                self.row('neg_one', 1, 0xBF800000, 0x3F800000, 24)]
        status, counters, _rows, _lanes, _tiers = m.judge_directed(
            rows, PEER, None, ())
        self.assertEqual(status, 'fail')
        self.assertGreater(counters['flag_fail'], 0)
        self.assertGreater(counters['semantic_fail'], 0)

    def test_loader_accepts_peer_rows_and_rejects_mismatch(self):
        row = self.row('one', 0, 0x3F800000, 0x00000000, 24, n=4)
        payload = ''.join('%08x%08x' % (x, y)
                          for x, y in zip(row['x_bits'], row['y_bits']))
        fields = {name: value for name, value in row.items()
                  if name in m.CELL_DIRECTED_FIELDS}
        fields['payload'] = payload
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'directed.csv'
            stream = io.StringIO(newline='')
            writer = csv.DictWriter(stream, fieldnames=m.CELL_DIRECTED_FIELDS)
            writer.writeheader()
            writer.writerow(fields)
            path.write_text(stream.getvalue(), encoding='utf-8')
            loaded = m.load_cell_directed(path, PEER)
            self.assertEqual(loaded[0]['function'], PEER)
            with self.assertRaises(ValueError):
                m.load_cell_directed(path, DIRECTED)


class ExpfGroupsRequiredTests(unittest.TestCase):
    def test_directed_cell_gate_refuses_not_checked_state(self):
        with tempfile.TemporaryDirectory() as temp:
            base = ['--cell-gate', 'lanes.csv.gz', '--complete', 'COMPLETE.csv',
                    '--oracle-dir', temp, '--lmuls', '1', '--samples', '2',
                    '--out-dir', str(Path(temp) / 'judge'), '--functions', DIRECTED]
            stream = io.StringIO()
            with contextlib.redirect_stderr(stream):
                code = m.cell_main(base)
            self.assertEqual(code, 1)
            self.assertIn('requires --groups', stream.getvalue())


class CellGroupsDigestIntegrationTests(unittest.TestCase):
    """cell_main must reject a groups file that no longer matches the capture."""

    def test_cell_main_binds_groups_digest_and_passes_corpus_x(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            lanes = root / 'lanes.csv.gz'
            lanes.write_bytes(b'lanes')
            groups = root / 'groups.csv.gz'
            groups.write_bytes(b'groups-original')
            complete = root / 'COMPLETE.csv'
            complete.write_text('role,value\n', encoding='utf-8')
            semantics = root / 'semantics.c'
            semantics.write_text('static const unsigned special[] = {0x3f800000U};\n',
                                 encoding='utf-8')
            corpus_x = array.array('I', [0x3F800000])
            corpus = {'count': 1, 'x': corpus_x, 'sha256': 'a' * 64}
            summary = dict((field, 0) for field in m.CELL_SUMMARY_FIELDS)
            summary.update(function=BASELINE, interface='Nx', lmul='1', mask='unmasked',
                           state='pass', verdict='pass')
            complete_values = {'groups_sha256': hashlib.sha256(groups.read_bytes()).hexdigest()}
            dummy = mock.Mock()
            dummy.path = 'dummy-mpfr'
            dummy.version = '0'
            base = ['--cell-gate', str(lanes), '--complete', str(complete),
                    '--oracle-dir', str(root), '--functions', BASELINE, '--lmuls', '1',
                    '--samples', '1', '--groups', str(groups)]
            with mock.patch.object(m, 'load_cell_corpus', return_value=corpus), \
                 mock.patch.object(m, 'load_cell_semantics', return_value=(semantics, [])), \
                 mock.patch.object(m, 'load_cell_complete', return_value=complete_values), \
                 mock.patch.object(m, 'load_cell_lanes', return_value={}), \
                 mock.patch.object(m, 'cell_gate', return_value=([summary], [])), \
                 mock.patch.object(m, 'MPFR', return_value=dummy), \
                 mock.patch.object(m, 'load_cell_state',
                                   return_value=({'groups': 1, 'state_fail': 0,
                                                  'flag_fail': 0, 'flag_evidence': 0,
                                                  'errno_evidence': 0,
                                                  'flag_unresolved': 0,
                                                  'vl_contract': 0}, [])) as state_mock:
                stderr = io.StringIO()
                with contextlib.redirect_stderr(stderr):
                    code = m.cell_main(base + ['--out-dir', str(root / 'out-ok')])
                self.assertEqual(code, 0, stderr.getvalue())
                self.assertEqual(state_mock.call_args.kwargs['corpus_x'], corpus_x)
                groups.write_bytes(b'groups-tampered')
                stderr = io.StringIO()
                with contextlib.redirect_stderr(stderr):
                    code = m.cell_main(base + ['--out-dir', str(root / 'out-bad')])
                self.assertEqual(code, 1)
                self.assertIn('groups SHA256', stderr.getvalue())


class DirectedRecordParserTests(unittest.TestCase):
    def payload(self, xs, ys):
        return ''.join('%08x%08x' % (x, y) for x, y in zip(xs, ys))

    def test_parse_directed_roundtrip(self):
        xs = [0x00000000, 0x00000000, 0x00000000, 0x00000000]
        ys = [0x3F800000] * 4
        parts = ('RA_DIRECTED pos_zero 1 0 4 4 24 89 24 ' + self.payload(xs, ys)).split()
        row = r.parse_directed(parts, DIRECTED)
        self.assertEqual((row['lmul'], row['case_id'], row['n']), (1, 0, 4))
        self.assertEqual(r.parse_directed(parts, PEER)['tag'], 'pos_zero')
        self.assertEqual(row['flags'], 24)
        self.assertEqual(row['preset'], 24)
        self.assertEqual(row['x_bits'], xs)
        self.assertEqual(row['y_bits'], ys)

    def test_parse_directed_accepts_only_the_fixed_contract(self):
        n, cases = r.directed_contract_cases(1)
        for case_id, (tag, xs) in enumerate(cases):
            ys = [0x3F800000] * n
            parts = ('RA_DIRECTED %s 1 %d %d %d 24 89 24 %s'
                     % (tag, case_id, n, n, self.payload(xs, ys))).split()
            row = r.parse_directed(parts, DIRECTED)
            self.assertEqual((row['tag'], row['case_id']), (tag, case_id))

    def test_parse_directed_rejects_bad_records(self):
        n, cases = r.directed_contract_cases(1)
        tag, xs = cases[0]
        good = ('RA_DIRECTED %s 1 0 %d %d 24 89 24 %s'
                % (tag, n, n, self.payload(xs, [0x3F800000] * n))).split()
        self.assertEqual(r.parse_directed(good, DIRECTED)['n'], n)
        one_index = next(i for i, (_tag, one_xs) in enumerate(cases)
                         if one_xs[0] == 0x3F800000)
        one_tag, one_xs = cases[one_index]
        good_one = ('RA_DIRECTED %s 1 %d %d %d 24 89 24 %s'
                    % (one_tag, one_index, n, n,
                       self.payload(one_xs, [0x3F800000] * n))).split()
        damages = {
            'payload': lambda p: p[:-1] + [p[-1][:-1]],
            'preset': lambda p: p[:8] + ['0'] + p[9:],
            'lmul': lambda p: p[:2] + ['3'] + p[3:],
            'n': lambda p: p[:4] + ['3'] + p[5:],
            'tag': lambda p: p[:1] + ['bogus'] + p[2:],
            'x_bits': lambda p: p[:9] + ['00000000' + p[9][8:]] + p[10:],
        }
        for name, damage in damages.items():
            parts = good_one if name == 'x_bits' else good
            with self.subTest(name=name), self.assertRaises(ValueError):
                r.parse_directed(damage(list(parts)), DIRECTED)
        with self.assertRaises(ValueError):
            r.parse_directed(good, BASELINE)


class ExpfDirectedAnalyzerTests(unittest.TestCase):
    """The directed cell analyzer consumes RA_DIRECTED before RA_COMPLETE."""

    def lines(self, lmul=8, samples=3):
        xs = [0x3F800000, 0x42B17218, 0xC2CFF1B4][:samples]
        corpus = (array.array('I', xs), None, array.array('I', xs))
        sem = [(0x3F800000, 0), (0x42B17218, 0)]
        lines = [f'RA_TLS {DIRECTED} 4096 4096 4096 1 4 4',
                 f'RA_CONFIG {DIRECTED} 16 {samples} {len(sem)} 2']
        count = lanes = 0
        for kind, gid, n, emit, incoming, cells in r.expected_groups(
                DIRECTED, 0, lmul, 16, corpus, sem,
                oracle_count=samples, semantic_mixed=r.CELL_SEMANTIC_MIXED,
                semantic_ivs=r.CELL_SEMANTIC_IVS, cells=True):
            payload = ''.join('%08x%08x' % (x, x) for x, _z in cells)
            lines.append('RA_GROUP 0 %d 0 0 %s %d %d %d %d %d 0 0 %s'
                         % (lmul, kind, gid, n, emit, incoming, 0, payload))
            count += 1
            lanes += emit if kind == 'C' else 0
        payload = ''.join('%08x%08x' % (0, 0) for _ in range(32))
        lines.append('RA_DIRECTED pos_zero 8 0 32 32 24 89 24 ' + payload)
        lines.append(f'RA_COMPLETE {DIRECTED} {count} {lanes} 0')
        return lines, corpus, sem

    def test_directed_records_are_collected(self):
        lines, corpus, sem = self.lines()
        with tempfile.TemporaryDirectory() as temp:
            uart = Path(temp) / 'uart'
            uart.write_text('\n'.join(lines) + '\n', encoding='utf-8')
            stream = io.StringIO(newline='')
            directed = []
            coverage = []
            with mock.patch.object(r, 'oracle', return_value=corpus), \
                    mock.patch.object(r, 'semantics', return_value=(Path('fake'), sem)), \
                    mock.patch.dict(r.FIXTURES, {DIRECTED: ('x', 3, 2, 'fake')}):
                result = r.analyze_function(
                    DIRECTED, uart, Path(temp), csv.writer(stream),
                    csv.DictWriter(io.StringIO(), fieldnames=r.GROUP_FIELDS), [],
                    [], 4, samples=3, nx_only=True, coverage_rows=coverage,
                    lmuls=(8,), directed_rows=directed)
        self.assertEqual(result[0], 16)
        self.assertEqual(len(directed), 1)
        self.assertEqual(directed[0]['tag'], 'pos_zero')
        self.assertEqual(directed[0]['lmul'], 8)
        self.assertEqual(directed[0]['n'], 32)
        self.assertEqual(directed[0]['x_bits'], [0] * 32)
        self.assertEqual(directed[0]['y_bits'], [0] * 32)


class ExpfHeaderHardGateTests(unittest.TestCase):
    def test_only_directed_cell_headers_define_gate(self):
        for function in (DIRECTED, PEER):
            with self.subTest(function=function):
                self.assertIn('#define RA_ABI_GATE 1',
                              '\n'.join(r.cell_case_lines(function, Path('x'),
                                                          [(0, 0)], (1,), 8)))
        self.assertNotIn('#define RA_ABI_GATE 1',
                         '\n'.join(r.cell_case_lines(BASELINE, Path('x'), [(0, 0)], (1,), 8)))
