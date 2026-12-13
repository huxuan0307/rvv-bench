#!/usr/bin/env python3
"""候选归档构建器与"每格一镜像"split 门禁的主机单测；不使用目标程序或仿真器。

覆盖三类规则：
1. ``build_candidate_archive.py``：布局契约、``--help`` 不落盘、符号校验拒绝
   缺格（错误里必须出现具体符号名）；
2. ``build.py``：``--math-archive`` 与 ``--split-modes`` 的组合按归档符号放开，
   不按函数名白名单；split 仍要求 grid/LTO/nx；归档缺格时报缺符号而不是静默掉格；
3. ``runner_common.expected_plan`` + ``compact_csv``：单模式 csv3 计划与
   单模式 CSV 解析不再只认 f64 家族。

被测函数来自共享注册表的角色与构建族，本文件不携带函数名字面量。
"""

import argparse
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / 'script'
GCC = Path('/nfs/share/huxuan/compiler/riscv-gnu-toolchain-gcc16.1.0-kmhv3-ver1-9d5f6f5a4864'
           '/bin/riscv64-unknown-linux-gnu-gcc')
TOOLS = GCC.parent if (GCC.parent / 'riscv64-unknown-linux-gnu-ar').is_file() else None
STABLE_GCC = Path('/nfs/share/riscv-toolchain-gcc16.1.0-260715-nightly'
                  '/bin/riscv64-unknown-linux-gnu-gcc')
STABLE_PREFIX = STABLE_GCC.parents[1]


def load(name, relative):
    path = SCRIPT / relative
    spec = importlib.util.spec_from_file_location('_libmvec_host_' + name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


builder = load('candidate_archive', 'migration/build_candidate_archive.py')
sys.path.insert(0, str(SCRIPT / 'throughput'))
sys.path.insert(0, str(SCRIPT))
import compact_csv  # noqa: E402
import runner_common  # noqa: E402
import function_registry as registry  # noqa: E402

CANDIDATE = registry.role('candidate')
CANDIDATE_ALT = registry.role('candidate_alt')
PEER = registry.role('paired_peer')
OTHER = next(name for name in registry.BUILD_FUNCTIONS if name != CANDIDATE)


def gcc_args():
    return ['--gcc', str(GCC)]


def vfloat(function, lmul):
    return f'vfloat{registry.function_sew(function)}m{lmul}_t'


def vla_entry(function, lmul):
    """One vector-ABI entry exporting the registered Nx symbol."""
    return (f'__attribute__((riscv_vector_cc)) {vfloat(function, lmul)} '
            f'{registry.entry_symbol(function, lmul)}({vfloat(function, lmul)} x) '
            '{ return x; }\n')


def fixed_entry(function, lmul):
    """A fixed-length sibling entry that must not be mistaken for the Nx cell."""
    return (f'__attribute__((riscv_vector_cc)) {vfloat(function, lmul)} '
            f'_ZGV{lmul}N4v_{function}({vfloat(function, lmul)} x) {{ return x; }}\n')


class ArgumentTests(unittest.TestCase):
    def test_lmuls_arg(self):
        self.assertEqual(builder.lmuls_arg('8,1,4,2'), (1, 2, 4, 8))
        for bad in ('', '1,1', '3', '1,,2', 'm1'):
            with self.subTest(bad=bad), self.assertRaises(argparse.ArgumentTypeError):
                builder.lmuls_arg(bad)

    def test_define_arg(self):
        self.assertEqual(builder.define_arg('SIXMATH_COLD_DISPATCH=1'),
                         ('SIXMATH_COLD_DISPATCH', '1'))
        for bad in ('FLAG', '=1', 'A=1 2'):
            with self.subTest(bad=bad), self.assertRaises(argparse.ArgumentTypeError):
                builder.define_arg(bad)

    def test_help_writes_nothing(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = subprocess.run([sys.executable, '-B', str(SCRIPT / 'migration' /
                                                           'build_candidate_archive.py'),
                                   '--help'], cwd=tmp, capture_output=True, text=True)
            self.assertEqual(proc.returncode, 0)
            self.assertIn('--source', proc.stdout)
            self.assertEqual(os.listdir(tmp), [])


class LayoutTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name) / 'algo-migration'
        (self.root / CANDIDATE).mkdir(parents=True)

    def tearDown(self):
        self.tmp.cleanup()

    def test_missing_entry_names_the_file(self):
        with self.assertRaises(ValueError) as caught:
            builder.entry_plan(self.root, 'glibc', CANDIDATE, (1, 2))
        self.assertIn(f'{CANDIDATE}/glibc-{CANDIDATE}_m1.c', str(caught.exception))

    def test_entry_plan_is_function_first(self):
        """``<fn>/<variant>-<fn>_m<L>.c`` 是唯一入口布局，不依赖旧兜底目录。"""
        for lmul in (1, 2):
            (self.root / CANDIDATE / f'glibc-{CANDIDATE}_m{lmul}.c').write_text('int x;\n')
        plan = builder.entry_plan(self.root, 'glibc', CANDIDATE, (1, 2))
        self.assertEqual(plan, [(1, f'{CANDIDATE}/glibc-{CANDIDATE}_m1.c'),
                                (2, f'{CANDIDATE}/glibc-{CANDIDATE}_m2.c')])

    def test_output_must_be_new_and_outside_source(self):
        (self.root / CANDIDATE / f'glibc-{CANDIDATE}_m1.c').write_text('int x;\n')
        existing = Path(self.tmp.name) / 'out'
        existing.mkdir()
        with self.assertRaises(ValueError):
            builder.build(_args(self.root, existing, lmuls=(1,)))
        with self.assertRaises(ValueError):
            builder.build(_args(self.root, self.root / 'inside', lmuls=(1,)))


def _args(source, output, *, lmuls=(1,), support=(), variant='glibc', functions=CANDIDATE):
    return argparse.Namespace(variant=variant, source=source, functions=functions,
                              lmuls=lmuls, cells='vla-nomask',
                              support=list(support), define=[], gcc=GCC,
                              output=output)


@unittest.skipIf(TOOLS is None, '需要本机 RV64 工具链才能编译对象')
class SymbolTests(unittest.TestCase):
    """真编真验：符号校验按"请求格必须存在、非请求 VLA 格不得出现"。"""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name) / 'algo-migration'
        (self.root / CANDIDATE).mkdir(parents=True)
        # 一个合法入口：只导出请求格的 Nx 符号，并额外导出一个 fixed 入口。
        (self.root / CANDIDATE / f'stub-{CANDIDATE}_m1.c').write_text(ENTRY,
                                                                      encoding='utf-8')

    def tearDown(self):
        self.tmp.cleanup()

    def test_missing_cell_symbol_is_named(self):
        """请求 m2 但归档里没有该格 Nx 入口：错误必须点名该符号。"""
        source = Path(self.tmp.name) / 'copy'
        shutil.copytree(self.root, source)
        (source / CANDIDATE / f'stub-{CANDIDATE}_m2.c').write_text(ENTRY_M2_FIXED,
                                                                       encoding='utf-8')
        out = Path(self.tmp.name) / 'out-m2'
        with self.assertRaises(ValueError) as caught:
            builder.build(_args(source, out, lmuls=(1, 2), variant='stub'))
        self.assertIn(registry.entry_symbol(CANDIDATE, 2), str(caught.exception))

    def test_unrequested_lmul_cell_is_rejected(self):
        """请求 m1 的归档里出现未请求格的 Nx 入口：拒收，防止错格被测。"""
        source = Path(self.tmp.name) / 'copy2'
        shutil.copytree(self.root, source)
        (source / CANDIDATE / f'stub-{CANDIDATE}_m1.c').write_text(ENTRY + ENTRY_M2,
                                                                       encoding='utf-8')
        out = Path(self.tmp.name) / 'out-stray'
        with self.assertRaises(ValueError) as caught:
            builder.build(_args(source, out, lmuls=(1,), variant='stub'))
        self.assertIn(registry.entry_symbol(CANDIDATE, 2), str(caught.exception))

    def test_built_archive_exports_requested_cell(self):
        out = Path(self.tmp.name) / 'out-ok'
        builder.build(_args(self.root, out, lmuls=(1,), variant='stub'))
        self.assertTrue((out / 'libmvec-stub.a').is_file())
        manifest = (out / 'manifest.json').read_text()
        self.assertIn(registry.entry_symbol(CANDIDATE, 1), manifest)
        self.assertIn('VARIANT_CC', manifest)

    def test_requested_alt_cells_are_checked_by_symbol(self):
        """另一 f32 家族走同一条按格符号校验：请求格必须存在，且必须带向量调用约定。"""
        root = Path(self.tmp.name) / f'{CANDIDATE_ALT}-algo'
        (root / CANDIDATE_ALT).mkdir(parents=True)
        (root / CANDIDATE_ALT / f'stub-{CANDIDATE_ALT}_m1.c').write_text(ENTRY_ALT,
                                                                          encoding='utf-8')
        (root / CANDIDATE_ALT / f'stub-{CANDIDATE_ALT}_m2.c').write_text(ENTRY_ALT_M2,
                                                                          encoding='utf-8')
        out = Path(self.tmp.name) / f'out-{CANDIDATE_ALT}'
        builder.build(_args(root, out, lmuls=(1, 2), variant='stub', functions=CANDIDATE_ALT))
        manifest = json.loads((out / 'manifest.json').read_text(encoding='utf-8'))
        self.assertEqual(sorted(manifest['symbols'][CANDIDATE_ALT]['cells']),
                         sorted([registry.entry_symbol(CANDIDATE_ALT, 1),
                                 registry.entry_symbol(CANDIDATE_ALT, 2)]))
        self.assertTrue((out / 'libmvec-stub.a').is_file())

    def test_wrong_function_exports_are_rejected_for_alt(self):
        """请求另一家族却只导出候选家族符号：必须点名缺失的入口符号。"""
        root = Path(self.tmp.name) / 'wrong-fn'
        (root / CANDIDATE_ALT).mkdir(parents=True)
        (root / CANDIDATE_ALT / f'stub-{CANDIDATE_ALT}_m1.c').write_text(ENTRY,
                                                                          encoding='utf-8')
        with self.assertRaises(ValueError) as caught:
            builder.build(_args(root, Path(self.tmp.name) / 'out-wrong',
                                lmuls=(1,), variant='stub', functions=CANDIDATE_ALT))
        self.assertIn(registry.entry_symbol(CANDIDATE_ALT, 1), str(caught.exception))


# 最小可用入口：一个请求格 VLA 入口 + 一个同 TU 的 fixed 入口（模拟 glibc 变体）。
ENTRY = ('#include <riscv_vector.h>\n'
         + vla_entry(CANDIDATE, 1) + fixed_entry(CANDIDATE, 1))
ENTRY_M2 = '#include <riscv_vector.h>\n' + vla_entry(CANDIDATE, 2)
# 另一家族的最小可用入口：只导出请求格 Nx 符号。
ENTRY_ALT = '#include <riscv_vector.h>\n' + vla_entry(CANDIDATE_ALT, 1)
ENTRY_ALT_M2 = '#include <riscv_vector.h>\n' + vla_entry(CANDIDATE_ALT, 2)
# m2 入口只导出 fixed 长度入口，没有请求格的 Nx 符号。
ENTRY_M2_FIXED = ('#include <riscv_vector.h>\n' + fixed_entry(CANDIDATE, 2)
                  + 'int stub_m2_marker(void) { return 1; }\n')


# 源内共用常量表：``common/<variant>/*.c`` 自动编成 support 对象。
COMMON_FILE = f'stub-{CANDIDATE}-tables.c'
COMMON_TABLE = f'const float stub_{CANDIDATE}_table[2] = {{1.0f, 2.0f}};\n'
ENTRY_COMMON = (
    '#include <riscv_vector.h>\n'
    f'extern const float stub_{CANDIDATE}_table[2];\n'
    f'__attribute__((riscv_vector_cc)) {vfloat(CANDIDATE, 1)} '
    f'{registry.entry_symbol(CANDIDATE, 1)}({vfloat(CANDIDATE, 1)} x)\n'
    '{\n'
    f'  size_t vl = __riscv_vsetvlmax_e{registry.function_sew(CANDIDATE)}m1();\n'
    f'  {vfloat(CANDIDATE, 1)} k = __riscv_vfmv_v_f_f{registry.function_sew(CANDIDATE)}m1'
    f'(stub_{CANDIDATE}_table[0], vl);\n'
    f'  return __riscv_vfadd_vv_f{registry.function_sew(CANDIDATE)}m1(x, k, vl);\n'
    '}\n')


@unittest.skipIf(TOOLS is None, '需要本机 RV64 工具链才能编译对象')
class CommonSupportTests(unittest.TestCase):
    """``common/<variant>/*.c`` 是每源共用纯常量表单元，自动进 support 对象。"""

    def test_common_dir_is_compiled_as_support(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / 'algo-migration'
            (root / CANDIDATE).mkdir(parents=True)
            (root / 'common' / 'stub').mkdir(parents=True)
            (root / 'common' / 'stub' / COMMON_FILE).write_text(
                COMMON_TABLE, encoding='utf-8')
            (root / CANDIDATE / f'stub-{CANDIDATE}_m1.c').write_text(ENTRY_COMMON,
                                                                     encoding='utf-8')
            out = Path(tmp) / 'out'
            builder.build(_args(root, out, lmuls=(1,), variant='stub'))
            manifest = json.loads((out / 'manifest.json').read_text(encoding='utf-8'))
            self.assertEqual(manifest['support'], [f'common/stub/{COMMON_FILE}'])
            self.assertEqual(manifest['support_objects'],
                             [f'support-{COMMON_FILE[:-2]}.o'])
            self.assertEqual(manifest['members'][0], f'support-{COMMON_FILE[:-2]}.o')


class SplitGateTests(unittest.TestCase):
    """build.py 的组合门禁：不启动编译器也能判定的部分。"""

    @classmethod
    def setUpClass(cls):
        # --prefix 只要求是现存的目录；用 tmp 目录，不绑定某个工具链路径。
        cls._prefix = Path(tempfile.mkdtemp(prefix='libmvec-split-gate-'))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls._prefix, ignore_errors=True)

    def run_build(self, *argv):
        script = SCRIPT / 'throughput' / 'build.py'
        with tempfile.TemporaryDirectory() as tmp:
            proc = subprocess.run([sys.executable, '-B', str(script), *argv],
                                  cwd=tmp, capture_output=True, text=True)
        return proc

    def base(self, **extra):
        argv = ['--prefix', str(self._prefix), '--output', 'out',
                '--data-dir', '.', '--case', CANDIDATE, '--profile', 'grid',
                '--lengths', '16', '--batches', '1', '--timing-repeat', '1',
                '--lto', '--direct-interface', 'nx', '--split-modes']
        for key, value in extra.items():
            argv += ['--' + key.replace('_', '-'), value]
        return argv

    def scalar_base(self, **extra):
        argv = ['--prefix', str(self._prefix), '--output', 'out',
                '--data-dir', '.', '--case', CANDIDATE, '--profile', 'grid',
                '--lengths', '16', '--batches', '1', '--timing-repeat', '1',
                '--lto', '--scalar-baseline']
        for key, value in extra.items():
            argv += ['--' + key.replace('_', '-'), value]
        return argv

    def test_scalar_baseline_rejects_math_archive(self):
        argv = self.scalar_base(math_archive='/nonexistent/libmvec-candidate.a')
        proc = self.run_build(*argv)
        self.assertEqual(proc.returncode, 2, proc.stderr)
        self.assertIn('mutually exclusive', proc.stderr)

    def test_scalar_baseline_rejects_split_modes(self):
        argv = self.base()
        argv.append('--scalar-baseline')
        proc = self.run_build(*argv)
        self.assertEqual(proc.returncode, 2, proc.stderr)
        self.assertIn('do not use --split-modes', proc.stderr)

    def test_scalar_baseline_rejects_accuracy_cases(self):
        argv = self.scalar_base()
        argv[argv.index('--case') + 1] = 'abi-public'
        proc = self.run_build(*argv)
        self.assertEqual(proc.returncode, 2, proc.stderr)
        self.assertIn('measurement cases', proc.stderr)

    def test_math_archive_with_split_is_gated_by_symbols_not_names(self):
        # The split chain links a replacement archive for any registered
        # function.  With a nonexistent archive every --case must reach the
        # archive check instead of a name restriction.
        for function in registry.BUILD_FUNCTIONS:
            with self.subTest(function=function):
                argv = self.base()
                argv[argv.index('--case') + 1] = function
                argv += ['--math-archive', '/nonexistent/libmvec-candidate.a']
                proc = self.run_build(*argv)
                self.assertEqual(proc.returncode, 2, proc.stderr)
                self.assertIn('math archive does not exist', proc.stderr)
                self.assertNotIn('restricted to', proc.stderr)
        # A mixed case list is a normal multi-function split request.
        argv = self.base()
        argv += ['--case', OTHER, '--math-archive', '/nonexistent/libmvec-candidate.a']
        proc = self.run_build(*argv)
        self.assertEqual(proc.returncode, 2, proc.stderr)
        self.assertIn('math archive does not exist', proc.stderr)
        self.assertNotIn('restricted to', proc.stderr)

    def test_missing_math_archive_is_rejected(self):
        argv = self.base(math_archive='/nonexistent/libmvec-candidate.a')
        proc = self.run_build(*argv)
        self.assertEqual(proc.returncode, 2, proc.stderr)
        self.assertIn('math archive does not exist', proc.stderr)

    def test_split_still_requires_grid_lto_nx(self):
        argv = self.base(math_archive='/nonexistent/libmvec-candidate.a')
        argv[argv.index('--profile') + 1] = 'full'
        proc = self.run_build(*argv)
        self.assertEqual(proc.returncode, 2, proc.stderr)
        self.assertIn('frozen corpus functions, grid, LTO', proc.stderr)


class ScalarBaselineBuildTests(unittest.TestCase):
    """标量基线不依赖安装版 libmvec；构建器不能为基线保留向量库前置条件。"""

    @unittest.skipUnless(
        STABLE_GCC.is_file()
        and not (STABLE_PREFIX / 'sysroot/usr/lib/libmvec.a').exists(),
        '需要没有安装版 libmvec 的稳定工具链')
    def test_scalar_baseline_builds_without_installed_libmvec(self):
        stamp = datetime.now().strftime('%Y%m%d-%H%M%S')
        with tempfile.TemporaryDirectory(prefix=stamp + '-scalar-baseline-') as tmp:
            root = Path(tmp)
            data = root / 'data'
            data.mkdir()
            values = ','.join('0x3f800000U' for _ in range(16))
            (data / f'{CANDIDATE}.h').write_text(
                '#include <stdint.h>\n'
                '#define ORACLE_LIMIT 2\n'
                '#define DATA_COUNT 16\n'
                f'static const uint32_t input_bits[DATA_COUNT] = {{{values}}};\n'
                f'static const uint32_t second_bits[DATA_COUNT] = {{{values}}};\n'
                f'static const uint32_t reference_bits[DATA_COUNT] = {{{values}}};\n',
                encoding='utf-8')
            out = root / 'out'
            proc = subprocess.run(
                [sys.executable, '-B', str(SCRIPT / 'throughput' / 'build.py'),
                 '--prefix', str(STABLE_PREFIX), '--data-dir', str(data),
                 '--output', str(out), '--case', CANDIDATE, '--profile', 'grid',
                 '--lengths', '16', '--batches', '1', '--timing-repeat', '1',
                 '--lto', '--scalar-baseline'],
                cwd=tmp, capture_output=True, text=True,
                env={**os.environ, 'PYTHONDONTWRITEBYTECODE': '1'})
            self.assertEqual(proc.returncode, 0, proc.stderr)
            manifest = json.loads((out / 'manifest.json').read_text(encoding='utf-8'))
            self.assertTrue(manifest['scalar_baseline'])
            self.assertNotIn('libmvec.a', manifest['toolchain']['libraries'])
            case = manifest['cases'][0]
            self.assertEqual(case['expected']['modes'], ['scalar_strict'])
            self.assertNotIn('vector_archive', case)
            self.assertEqual(case['linked_mode_call_sites'], 1)


class SingleModePlanTests(unittest.TestCase):
    """f32 单模式 csv3 计划与单模式 CSV 解析。"""

    def manifest_case(self, function=CANDIDATE, mode='direct_m4'):
        return {
            'name': f'perf-{function}-{mode}',
            'suite': 'performance',
            'status': 'built',
            'path': f'perf-{function}-{mode}/perf-{function}-{mode}.bin',
            'sha256': '0' * 64,
            'required_markers': [f'E,perf-{function}-{mode},pass'],
            'expected': {
                'function': function, 'profile': 'grid', 'wire_format': 'csv3',
                'modes': [mode], 'timing_repeat': 4, 'lengths': [128], 'batches': [1],
                'calibration_modes': ['rdcycle', 'empty', 'copy'],
                'order_policy': 'rotate-all-4', 'rounds': 10,
                'sample_count': 10, 'calibration_count': 30, 'min_checks': 1000,
                'phases': {'first': 1, 'steady': 7, 'warmup': 2},
            },
        }

    def test_candidate_direct_cells_plan_is_accepted(self):
        for mode in ('direct_m1', 'direct_m2', 'direct_m4', 'direct_m8'):
            with self.subTest(mode=mode):
                plan = runner_common.expected_plan(
                    self.manifest_case(mode=mode), 'performance',
                    f'perf-{CANDIDATE}-' + mode)
                self.assertEqual(plan['modes'], [mode])
                self.assertEqual(plan['wire_format'], 'csv3')

    def test_peer_single_mode_plan_is_accepted(self):
        # The peer shares the single-mode chain (the diagnostic re-run entry
        # uses exactly this combination).
        for mode in ('direct_m1', 'direct_m2', 'direct_m4', 'direct_m8'):
            with self.subTest(mode=mode):
                case = self.manifest_case(function=PEER, mode=mode)
                plan = runner_common.expected_plan(
                    case, 'performance', f'perf-{PEER}-' + mode)
                self.assertEqual(plan['function'], PEER)
                self.assertEqual(plan['modes'], [mode])
                self.assertEqual(plan['wire_format'], 'csv3')

    def test_scalar_single_mode_plan_is_accepted(self):
        # baseline 只测一个标量模式，不带任何向量/candidate 列。
        case = self.manifest_case(function=CANDIDATE, mode='scalar_strict')
        case['expected'].update(profile='full', lengths=[16, 128, 1024],
                                batches=[1, 4], sample_count=60,
                                calibration_count=180)
        case['name'] = f'perf-{CANDIDATE}-scalar_strict'
        plan = runner_common.expected_plan(
            case, 'performance', case['name'])
        self.assertEqual(plan['modes'], ['scalar_strict'])

    def test_unknown_single_mode_is_rejected(self):
        with self.assertRaises(runner_common.ManifestError):
            runner_common.expected_plan(
                self.manifest_case(mode='direct_m3'), 'performance',
                f'perf-{CANDIDATE}-direct_m3')

    def test_two_modes_are_not_a_single_mode_plan(self):
        case = self.manifest_case()
        case['expected']['modes'] = ['direct_m1', 'direct_m4']
        case['expected']['order_policy'] = 'rotate-all-2'
        with self.assertRaises(runner_common.ManifestError):
            runner_common.expected_plan(case, 'performance', f'perf-{CANDIDATE}-pair')


if __name__ == '__main__':
    unittest.main()
