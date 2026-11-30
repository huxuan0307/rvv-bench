"""binary32 (cosf, expf, logf) paired case table, header contract and seed parsing.

The tests are host-only: no simulator, no toolchain.  They pin the mapping
between the frozen binary32 corpus, the four VLA-unmasked cells, the
PAIR_PROBE_MASK bits of paired_probe_f32.inc and the manifest knobs that
paired_parse checks.
"""
from datetime import datetime
import os
from pathlib import Path
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / 'script' / 'latency'
sys.path.insert(0, str(SCRIPT))
import build_latency as builder
import paired_parse as wire

COSF_PROBES = ('m1_scalable_unmasked', 'm2_scalable_unmasked',
               'm4_scalable_unmasked', 'm8_scalable_unmasked')
EXPF_PROBES = COSF_PROBES
F32_PROBE_MASK = (1 << 1) | (1 << 5) | (1 << 10) | (1 << 14)


def fnv(values):
    h = 1469598103934665603
    for value in values:
        h = ((h ^ value) * 1099511628211) & wire.common.U64_MAX
    return h


class CaseTableTests(unittest.TestCase):
    def cases(self, function='cosf', vlen=128):
        args = builder.argparse.Namespace(only_case='', modes='latency',
                                          vlen=vlen, calib=False)
        return builder.pair_cases([function], args)[0]

    def test_four_vla_unmasked_cells_only(self):
        cases = self.cases()
        self.assertEqual([case['probe'] for case in cases], list(COSF_PROBES))
        self.assertEqual([case['case'] for case in cases],
                         ['cosf|m1|scalable|unmasked', 'cosf|m2|scalable|unmasked',
                          'cosf|m4|scalable|unmasked', 'cosf|m8|scalable|unmasked'])
        # The candidate archive defines _ZGV{L}Nxv_cosf only: a fixed or masked
        # cell would not link, so none is registered.
        self.assertEqual({case['function'] for case in cases}, {'cosf'})
        for case in cases:
            self.assertEqual(case['modes'], ['latency'])

    def test_expf_registers_the_same_four_cells(self):
        cases = self.cases('expf')
        self.assertEqual([case['probe'] for case in cases], list(EXPF_PROBES))
        self.assertEqual([case['case'] for case in cases],
                         ['expf|m1|scalable|unmasked', 'expf|m2|scalable|unmasked',
                          'expf|m4|scalable|unmasked', 'expf|m8|scalable|unmasked'])
        self.assertEqual({case['function'] for case in cases}, {'expf'})
        self.assertEqual([case['lanes'] for case in cases], [4, 8, 16, 32])
        for lmul, lanes in zip(('m1', 'm2', 'm4', 'm8'), (4, 8, 16, 32)):
            self.assertEqual(builder.pair_callee('expf', lmul, 'scalable', False),
                             f'_ZGV{lmul[1]}Nxv_expf')
        self.assertEqual(builder.pair_probe_mask(set(EXPF_PROBES)), F32_PROBE_MASK)
        specs = builder.pair_audit_specs('expf', set(EXPF_PROBES))
        self.assertEqual(sorted(specs), sorted(
            f'probe_expf_{name}' for name in EXPF_PROBES))
        self.assertEqual(specs['probe_expf_m8_scalable_unmasked']['callee'],
                         '_ZGV8Nxv_expf')
        self.assertEqual(builder.pair_defaults(['expf'])[0],
                         builder.PAIRED_F32_UNARY_DEFAULT_N)

    def test_logf_registers_the_same_four_cells(self):
        # logf shares the expf ABI shape: four VLA-unmasked Nx entries, one
        # vector argument, no vl.
        cases = self.cases('logf')
        self.assertEqual([case['probe'] for case in cases], list(EXPF_PROBES))
        self.assertEqual([case['case'] for case in cases],
                         ['logf|m1|scalable|unmasked', 'logf|m2|scalable|unmasked',
                          'logf|m4|scalable|unmasked', 'logf|m8|scalable|unmasked'])
        self.assertEqual({case['function'] for case in cases}, {'logf'})
        self.assertEqual([case['lanes'] for case in cases], [4, 8, 16, 32])
        for lmul in ('m1', 'm2', 'm4', 'm8'):
            self.assertEqual(builder.pair_callee('logf', lmul, 'scalable', False),
                             f'_ZGV{lmul[1]}Nxv_logf')
        self.assertEqual(builder.pair_probe_mask(set(EXPF_PROBES)), F32_PROBE_MASK)
        specs = builder.pair_audit_specs('logf', set(EXPF_PROBES))
        self.assertEqual(sorted(specs), sorted(
            f'probe_logf_{name}' for name in EXPF_PROBES))
        self.assertEqual(specs['probe_logf_m8_scalable_unmasked']['callee'],
                         '_ZGV8Nxv_logf')
        self.assertEqual(builder.pair_defaults(['logf'])[0],
                         builder.PAIRED_F32_UNARY_DEFAULT_N)

    def test_lane_counts_follow_sew32_and_vlen(self):
        self.assertEqual([case['lanes'] for case in self.cases()], [4, 8, 16, 32])
        self.assertEqual([case['lanes'] for case in self.cases(vlen=256)],
                         [8, 16, 32, 64])

    def test_callee_is_one_argument_vla_entry(self):
        for lmul, lanes in zip(('m1', 'm2', 'm4', 'm8'), (4, 8, 16, 32)):
            self.assertEqual(builder.pair_callee('cosf', lmul, 'scalable', False),
                             f'_ZGV{lmul[1]}Nxv_cosf')
        # binary64 keeps its two-lane m1 entry for the same case name.
        self.assertEqual(builder.pair_callee('sin', 'm1', 'scalable', False),
                         '_ZGV1Nxv_sin')

    def test_probe_mask_matches_the_binary32_table_bits(self):
        # paired_probe_f32.inc gates bit 1/5 m1/m2 and 10/14 m4/m8 scalable
        # unmasked; index 8 (m1_auto) stays clear because cosf has no auto probe.
        self.assertEqual(builder.pair_probe_mask(set(COSF_PROBES)), F32_PROBE_MASK)
        self.assertEqual(builder.pair_probe_mask({'m8_scalable_unmasked'}),
                         1 << 14)

    def test_audit_registers_latency_probes_only(self):
        specs = builder.pair_audit_specs('cosf', set(COSF_PROBES))
        self.assertEqual(sorted(specs), sorted(
            f'probe_cosf_{name}' for name in COSF_PROBES))
        self.assertEqual({spec['mode'] for spec in specs.values()}, {'latency'})
        self.assertEqual({spec['lmul'] for spec in specs.values()}, {1, 2, 4, 8})
        self.assertEqual(specs['probe_cosf_m8_scalable_unmasked']['callee'],
                         '_ZGV8Nxv_cosf')

    def test_unknown_case_is_rejected(self):
        args = builder.argparse.Namespace(only_case='m1_fixed_unmasked',
                                          modes='latency', vlen=128, calib=False)
        with self.assertRaises(SystemExit):
            builder.pair_cases(['cosf'], args)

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
        self.assertEqual(builder.pair_defaults(['cosf'])[0],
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

    def header(self, name='cosf.h', words=None, second=None, reference=None):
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
        builder.validate_paired_header(path, info, function='cosf',
                                       modes='latency')
        limit, prefix = wire.frozen_seeds(path, info, (512, 2), 'cosf', 'latency')
        self.assertEqual(limit, 4)
        self.assertEqual(prefix[2]['unary_fnv'],
                         f'{fnv([0x3f800000, 0x40000000]):x}')

    def test_expf_header_is_accepted(self):
        # expf shares the binary32 header contract; validate_paired_header adds
        # no exp-specific seed limit because the r-r bridge only needs finite
        # seeds and a finite reference.
        path, info = self.header(name='expf.h')
        builder.validate_paired_header(path, info, function='expf',
                                       modes='latency')
        limit, prefix = wire.frozen_seeds(path, info, (512, 2), 'expf', 'latency')
        self.assertEqual(limit, 4)
        self.assertEqual(prefix[2]['unary_fnv'],
                         f'{fnv([0x3f800000, 0x40000000]):x}')

    def test_binary64_words_in_a_float_header_are_rejected(self):
        path, info = self.header(words=['0x3ff0000000000000ULL'])
        with self.assertRaises(SystemExit):
            builder.validate_paired_header(path, info, function='cosf',
                                           modes='latency')
        with self.assertRaises(wire.ProtocolError):
            wire.frozen_seeds(path, info, (1,), 'cosf', 'latency')

    def test_infinite_and_zero_seeds_are_rejected(self):
        path, info = self.header(words=['0x7f800000U'])
        with self.assertRaises(SystemExit):
            builder.validate_paired_header(path, info, function='cosf',
                                           modes='latency')
        path, info = self.header(words=['0x00000000U'])
        with self.assertRaises(SystemExit):
            builder.validate_paired_header(path, info, function='cosf',
                                           modes='latency')

    def test_unarrays_are_ignored_but_shape_checked(self):
        path, info = self.header(second=['0x3f800000U'])
        with self.assertRaises(SystemExit):
            builder.validate_paired_header(path, info, function='cosf',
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
        knobs = dict(only_cases=';'.join(COSF_PROBES), lengths='512',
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
                   'members': ['cosf_m1.o']}
        header = Path('/example/cosf.h')
        return {
            'schema_version': 2, 'suite': 'libmvec-paired', 'protocol': 2,
            'wire_format': 'pair-compact-r', 'build_status': 'built', 'tag': 'cosf',
            'candidate': {'id': 'guest', 'lto': 'on', 'cross_lmul': 'none'},
            'functions': ['cosf'],
            'cases': [{'case': f'cosf|{probe.split("_")[0]}|scalable|unmasked',
                       'function': 'cosf', 'lanes': lanes, 'probe': probe,
                       'modes': ['latency']}
                      for probe, lanes in zip(COSF_PROBES, (4, 8, 16, 32))],
            'knobs': knobs,
            'data': {'frozen': True, 'headers': {'cosf.h': dict(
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
