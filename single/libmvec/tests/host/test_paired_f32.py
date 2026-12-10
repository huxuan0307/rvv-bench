"""binary32 paired case table, header contract and seed parsing.

The tests are host-only: no simulator, no toolchain.  They pin the mapping
between the frozen binary32 corpus, the four VLA-unmasked cells, the
PAIR_PROBE_MASK bits of paired_probe_f32.inc and the manifest knobs that
paired_parse checks.  The exercised functions come from the shared registry
roles, never from literals in this file.
"""
from contextlib import redirect_stderr
from datetime import datetime
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / 'script' / 'latency'
sys.path.insert(0, str(SCRIPT))
import build_latency as builder
import paired_parse as wire
import function_registry as registry

FUNCTION = registry.role('paired')
PEER = registry.role('paired_peer')
DIRECTED = registry.role('cell_directed')
PROBES = tuple(f'm{lmul}_scalable_unmasked' for lmul in registry.cell_lmuls(FUNCTION))
F32_PROBE_MASK = (1 << 1) | (1 << 5) | (1 << 10) | (1 << 14)


def fnv(values):
    h = 1469598103934665603
    for value in values:
        h = ((h ^ value) * 1099511628211) & wire.common.U64_MAX
    return h


class CliFunctionSelectionTests(unittest.TestCase):
    """``--protocol paired`` 必须在参数解析期要求显式 --functions。"""

    def run_cli(self, argv):
        stderr = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp, redirect_stderr(stderr), \
                self.assertRaises(SystemExit) as caught:
            builder.main([*argv, '--prefix', str(Path(tmp) / 'prefix'),
                          '--output', str(Path(tmp) / 'out')])
        return caught.exception.code, stderr.getvalue()

    def test_paired_build_requires_explicit_functions(self):
        code, err = self.run_cli(['--protocol', 'paired'])
        self.assertEqual(code, 2)
        self.assertIn('--functions is required', err)

    def test_explicit_registered_functions_pass_the_function_gate(self):
        for function in (FUNCTION, PEER):
            code, _ = self.run_cli(['--protocol', 'paired',
                                    '--functions', function])
            # 参数解析已通过：构建停在缺冻结输入目录，而不是缺 --functions。
            self.assertEqual(code, 'paired builds require --data-dir')

    def test_blank_functions_are_rejected_before_output_and_before_calib(self):
        # `--functions ', '` 会先通过“必填”检查，必须在注入 --calib 的 atan
        # 驱动之前、在创建输出目录之前就被拒绝。
        cases = (['--protocol', 'paired', '--functions', ', '],
                 ['--protocol', 'paired', '--functions', ' , '],
                 ['--protocol', 'paired', '--functions', ', ', '--calib'])
        for argv in cases:
            with tempfile.TemporaryDirectory() as tmp:
                out = Path(tmp) / 'out'
                stderr = io.StringIO()
                with redirect_stderr(stderr), self.assertRaises(SystemExit) as caught:
                    builder.main([*argv, '--prefix', str(Path(tmp) / 'prefix'),
                                  '--output', str(out)])
                self.assertEqual(caught.exception.code, 2)
                self.assertIn('--functions 不能为空', stderr.getvalue())
                self.assertFalse(out.exists(), out)

    def test_legacy_build_does_not_require_functions(self):
        code, _ = self.run_cli([])
        # 旧 LAT 路径行为不变：解析期不要求 --functions。
        self.assertEqual(code, 'these groups require --data-dir')


class CaseTableTests(unittest.TestCase):
    def cases(self, function=FUNCTION, vlen=128):
        args = builder.argparse.Namespace(only_case='', modes='latency',
                                          vlen=vlen, calib=False)
        return builder.pair_cases([function], args)[0]

    def test_four_vla_unmasked_cells_only(self):
        cases = self.cases()
        self.assertEqual([case['probe'] for case in cases], list(PROBES))
        self.assertEqual([case['case'] for case in cases],
                         [f'{FUNCTION}|{probe.split("_")[0]}|scalable|unmasked'
                          for probe in PROBES])
        # The candidate archive defines only the _ZGV{L}Nxv entry: a fixed or
        # masked cell would not link, so none is registered.
        self.assertEqual({case['function'] for case in cases}, {FUNCTION})
        for case in cases:
            self.assertEqual(case['modes'], ['latency'])

    def test_directed_peer_registers_the_same_four_cells(self):
        cases = self.cases(DIRECTED)
        self.assertEqual([case['probe'] for case in cases], list(PROBES))
        self.assertEqual([case['case'] for case in cases],
                         [f'{DIRECTED}|{probe.split("_")[0]}|scalable|unmasked'
                          for probe in PROBES])
        self.assertEqual({case['function'] for case in cases}, {DIRECTED})
        self.assertEqual([case['lanes'] for case in cases], [4, 8, 16, 32])
        for lmul, lanes in zip(('m1', 'm2', 'm4', 'm8'), (4, 8, 16, 32)):
            self.assertEqual(builder.pair_callee(DIRECTED, lmul, 'scalable', False),
                             registry.entry_symbol(DIRECTED, int(lmul[1])))
        self.assertEqual(builder.pair_probe_mask(set(PROBES)), F32_PROBE_MASK)
        specs = builder.pair_audit_specs(DIRECTED, set(PROBES))
        self.assertEqual(sorted(specs), sorted(
            f'probe_{DIRECTED}_{name}' for name in PROBES))
        self.assertEqual(specs[f'probe_{DIRECTED}_m8_scalable_unmasked']['callee'],
                         registry.entry_symbol(DIRECTED, 8))
        self.assertEqual(builder.pair_defaults([DIRECTED])[0],
                         builder.PAIRED_F32_UNARY_DEFAULT_N)

    def test_peer_registers_the_same_four_cells(self):
        # The peer shares the binary32 ABI shape: four VLA-unmasked Nx entries,
        # one vector argument, no vl.
        cases = self.cases(PEER)
        self.assertEqual([case['probe'] for case in cases], list(PROBES))
        self.assertEqual([case['case'] for case in cases],
                         [f'{PEER}|{probe.split("_")[0]}|scalable|unmasked'
                          for probe in PROBES])
        self.assertEqual({case['function'] for case in cases}, {PEER})
        self.assertEqual([case['lanes'] for case in cases], [4, 8, 16, 32])
        for _, lmul in zip(range(4), ('m1', 'm2', 'm4', 'm8')):
            self.assertEqual(builder.pair_callee(PEER, lmul, 'scalable', False),
                             registry.entry_symbol(PEER, int(lmul[1])))
        self.assertEqual(builder.pair_probe_mask(set(PROBES)), F32_PROBE_MASK)
        specs = builder.pair_audit_specs(PEER, set(PROBES))
        self.assertEqual(sorted(specs), sorted(
            f'probe_{PEER}_{name}' for name in PROBES))
        self.assertEqual(specs[f'probe_{PEER}_m8_scalable_unmasked']['callee'],
                         registry.entry_symbol(PEER, 8))
        self.assertEqual(builder.pair_defaults([PEER])[0],
                         builder.PAIRED_F32_UNARY_DEFAULT_N)

    def test_lane_counts_follow_sew32_and_vlen(self):
        self.assertEqual([case['lanes'] for case in self.cases()], [4, 8, 16, 32])
        self.assertEqual([case['lanes'] for case in self.cases(vlen=256)],
                         [8, 16, 32, 64])

    def test_callee_is_one_argument_vla_entry(self):
        for lmul, lanes in zip(('m1', 'm2', 'm4', 'm8'), (4, 8, 16, 32)):
            self.assertEqual(builder.pair_callee(FUNCTION, lmul, 'scalable', False),
                             registry.entry_symbol(FUNCTION, int(lmul[1])))
        # binary64 keeps its two-lane m1 entry for the same case name.
        self.assertEqual(builder.pair_callee('sin', 'm1', 'scalable', False),
                         '_ZGV1Nxv_sin')

    def test_probe_mask_matches_the_binary32_table_bits(self):
        # paired_probe_f32.inc gates bit 1/5 m1/m2 and 10/14 m4/m8 scalable
        # unmasked; index 8 (m1_auto) stays clear because the binary32
        # families register no auto probe.
        self.assertEqual(builder.pair_probe_mask(set(PROBES)), F32_PROBE_MASK)
        self.assertEqual(builder.pair_probe_mask({'m8_scalable_unmasked'}),
                         1 << 14)

    def test_audit_registers_latency_probes_only(self):
        specs = builder.pair_audit_specs(FUNCTION, set(PROBES))
        self.assertEqual(sorted(specs), sorted(
            f'probe_{FUNCTION}_{name}' for name in PROBES))
        self.assertEqual({spec['mode'] for spec in specs.values()}, {'latency'})
        self.assertEqual({spec['lmul'] for spec in specs.values()}, {1, 2, 4, 8})
        self.assertEqual(specs[f'probe_{FUNCTION}_m8_scalable_unmasked']['callee'],
                         registry.entry_symbol(FUNCTION, 8))

    def test_unknown_case_is_rejected(self):
        args = builder.argparse.Namespace(only_case='m1_fixed_unmasked',
                                          modes='latency', vlen=128, calib=False)
        with self.assertRaises(SystemExit):
            builder.pair_cases([FUNCTION], args)

    def test_lmuls_shorthand_forms(self):
        self.assertEqual(builder.pair_lmuls('1,2,4,8'),
                         ['m1', 'm2', 'm4', 'm8'])
        self.assertEqual(builder.pair_lmuls('m1, 2'), ['m1', 'm2'])
        for bad in ('3', '1,1', ',', '1,2,4,8,16'):
            with self.assertRaises(SystemExit):
                builder.pair_lmuls(bad)

    def test_cli_accepts_lmuls_and_cells(self):
        # The coder-facing vocabulary of the frozen ABI grid: --lmuls 1,2,4,8
        # --cells vla-nomask must reach argp arse without a separate code path.
        self.assertTrue(hasattr(builder, 'pair_lmuls'))
        source = Path(builder.__file__).read_text()
        self.assertIn('"--lmuls"', source)
        self.assertIn('"--cells"', source)

    def test_default_corpus_slice_is_wide_enough_for_m8(self):
        self.assertEqual(builder.pair_defaults([FUNCTION])[0],
                         builder.PAIRED_F32_UNARY_DEFAULT_N)
        self.assertEqual(builder.pair_defaults(['atan2'])[0],
                         builder.PAIRED_ATAN2_DEFAULT_N)


class HeaderContractTests(unittest.TestCase):
    def setUp(self):
        base = Path(os.environ.get('TEST_TMPDIR', tempfile.gettempdir())).resolve()
        stamp = datetime.now().strftime('%Y%m%d-%H%M%S')
        self.tmp = tempfile.TemporaryDirectory(prefix=f'{stamp}-paired-f32-host-', dir=base)
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def header(self, name=f'{FUNCTION}.h', words=None, second=None, reference=None):
        words = words or ['0x3f800000U', '0x40000000U', '0xc0a00000U', '0x41d0e73bU']
        second = second if second is not None else words
        reference = reference or ['0x3f800000U', '0x3f800000U', '0x3f800000U',
                                 '0x3f800000U']
        path = self.root / name
        path.write_text(
            '/* generated */\n#include <stdint.h>\n'
            f'#define DATA_COUNT {len(words)}\n#define ORACLE_LIMIT 1\n'
            'static const uint32_t input_bits[DATA_COUNT] = {'
            + ', '.join(words) + '};\n'
            'static const uint32_t second_bits[DATA_COUNT] = {'
            + ', '.join(second) + '};\n'
            'static const uint32_t reference_bits[DATA_COUNT] = {'
            + ', '.join(reference) + '};\n')
        return path, dict(DATA_COUNT=len(words), ORACLE_LIMIT=1,
                          path=str(path), sha256=wire.common.sha256(path))

    def test_binary32_header_is_accepted(self):
        path, info = self.header()
        builder.validate_paired_header(path, info, function=FUNCTION,
                                       modes='latency')
        limit, prefix = wire.frozen_seeds(path, info, (512, 2), FUNCTION, 'latency')
        self.assertEqual(limit, 4)
        self.assertEqual(prefix[2]['unary_fnv'],
                         f'{fnv([0x3f800000, 0x40000000]):x}')

    def test_directed_header_is_accepted(self):
        # The directed peer shares the binary32 header contract;
        # validate_paired_header adds no peer-specific seed limit because the
        # r-r bridge only needs finite seeds and a finite reference.
        path, info = self.header(name=f'{DIRECTED}.h')
        builder.validate_paired_header(path, info, function=DIRECTED,
                                       modes='latency')
        limit, prefix = wire.frozen_seeds(path, info, (512, 2), DIRECTED, 'latency')
        self.assertEqual(limit, 4)
        self.assertEqual(prefix[2]['unary_fnv'],
                         f'{fnv([0x3f800000, 0x40000000]):x}')

    def test_binary64_words_in_a_float_header_are_rejected(self):
        path, info = self.header(words=['0x3ff0000000000000ULL'])
        with self.assertRaises(SystemExit):
            builder.validate_paired_header(path, info, function=FUNCTION,
                                           modes='latency')
        with self.assertRaises(wire.ProtocolError):
            wire.frozen_seeds(path, info, (1,), FUNCTION, 'latency')

    def test_infinite_and_zero_seeds_are_rejected(self):
        path, info = self.header(words=['0x7f800000U'])
        with self.assertRaises(SystemExit):
            builder.validate_paired_header(path, info, function=FUNCTION,
                                           modes='latency')
        path, info = self.header(words=['0x00000000U'])
        with self.assertRaises(SystemExit):
            builder.validate_paired_header(path, info, function=FUNCTION,
                                           modes='latency')

    def test_unarrays_are_ignored_but_shape_checked(self):
        path, info = self.header(second=['0x3f800000U'])
        with self.assertRaises(SystemExit):
            builder.validate_paired_header(path, info, function=FUNCTION,
                                           modes='latency')
        # binary64 headers still reject a stray second_bits array.
        path, info = self.header(name='sin.h',
                                 words=['0x3ff0000000000000ULL'],
                                 second=['0x3ff0000000000000ULL'])
        with self.assertRaises(SystemExit):
            builder.validate_paired_header(path, info, function='sin',
                                           modes='latency')


class ManifestKnobTests(unittest.TestCase):
    """paired_parse recomputes the case table from the manifest knobs."""

    def knobs(self, **overrides):
        knobs = dict(only_cases=';'.join(PROBES), lengths='512',
                     batches='1', paired_k='1', streams='1', modes='latency',
                     rounds=8, serial=1, trace=False, timing_repeat='auto',
                     vlen=128, vlenb=16, calib=False,
                     fixed_lanes={'m1': 2, 'm2': 4},
                     scalable_lanes={'m1': 2, 'm2': 4},
                     f32_fixed_lanes={'m1': 4, 'm2': 8, 'm4': 16, 'm8': 32},
                     f32_scalable_lanes={'m1': 4, 'm2': 8, 'm4': 16, 'm8': 32})
        knobs.update(overrides)
        return knobs

    def manifest(self, knobs):
        archive = {'path': '/example/libvec.a', 'sha256': 'a' * 64,
                   'members': [f'{FUNCTION}_m1.o']}
        header = Path('/example') / f'{FUNCTION}.h'
        return {
            'schema_version': 2, 'suite': 'libmvec-paired', 'protocol': 2,
            'wire_format': 'pair-compact-r', 'build_status': 'built', 'tag': FUNCTION,
            'candidate': {'id': 'guest', 'lto': 'on', 'cross_lmul': 'none'},
            'functions': [FUNCTION],
            'cases': [{'case': f'{FUNCTION}|{probe.split("_")[0]}|scalable|unmasked',
                       'function': FUNCTION, 'lanes': lanes, 'probe': probe,
                       'modes': ['latency']}
                      for probe, lanes in zip(PROBES, (4, 8, 16, 32))],
            'knobs': knobs,
            'data': {'frozen': True, 'headers': {f'{FUNCTION}.h': dict(
                path=str(header), snapshot=str(header), sha256='b' * 64,
                DATA_COUNT=1024, ORACLE_LIMIT=1)}},
            'vector_archive': archive, 'math_archive': None,
            'audit': {'status': 'ok', 'findings': []},
            'artifacts': {},
        }

    def reject(self, knobs):
        with self.assertRaises(wire.ProtocolError) as caught:
            wire.load_plan(self.manifest(knobs), headers=Path('/example'))
        return str(caught.exception)

    def test_binary32_lanes_are_required(self):
        message = self.reject(self.knobs(f32_scalable_lanes={'m1': 2, 'm2': 4}))
        self.assertIn('binary32', message)

    def test_binary64_lane_maps_stay_mandatory(self):
        message = self.reject(self.knobs(fixed_lanes={'m1': 2}))
        self.assertIn('lane', message)


if __name__ == '__main__':
    unittest.main()
