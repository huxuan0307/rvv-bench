#!/usr/bin/env python3
"""候选归档构建器与"每格一镜像"split 门禁的主机单测；不使用目标程序或仿真器。

覆盖三类规则：
1. ``build_candidate_archive.py``：布局契约、``--help`` 不落盘、符号校验拒绝
   缺格（错误里必须出现具体符号名）；
2. ``build.py``：``--math-archive`` 与 ``--split-modes`` 的组合只对 cosf/expf
   放开，split 仍要求 grid/LTO/nx；归档缺格时报缺符号而不是静默掉格；
3. ``runner_common.expected_plan`` + ``compact_csv``：cosf 单模式 csv3 计划与
   单模式 CSV 解析不再只认 sin/exp。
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
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / 'script'
GCC = Path('/nfs/share/huxuan/compiler/riscv-gnu-toolchain-gcc16.1.0-kmhv3-ver1-9d5f6f5a4864'
           '/bin/riscv64-unknown-linux-gnu-gcc')
TOOLS = GCC.parent if (GCC.parent / 'riscv64-unknown-linux-gnu-ar').is_file() else None


def load(name, relative):
    path = SCRIPT / relative
    spec = importlib.util.spec_from_file_location('_libmvec_host_' + name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


builder = load('candidate_archive', 'migration/build_candidate_archive.py')
sys.path.insert(0, str(SCRIPT))
import compact_csv  # noqa: E402
import runner_common  # noqa: E402


def gcc_args():
    return ['--gcc', str(GCC)]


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
        (self.root / 'entries' / 'cosf').mkdir(parents=True)
        (self.root / 'kernels' / 'common').mkdir(parents=True)

    def tearDown(self):
        self.tmp.cleanup()

    def test_missing_entry_names_the_file(self):
        with self.assertRaises(ValueError) as caught:
            builder.entry_plan(self.root, 'glibc', 'cosf', (1, 2))
        self.assertIn('entries/cosf/glibc_m1.c', str(caught.exception))

    def test_per_cell_core_preferred_over_shared(self):
        for lmul in (1, 2):
            (self.root / 'entries' / 'cosf' / f'glibc_m{lmul}.c').write_text('int x;\n')
        (self.root / 'kernels' / 'cosf').mkdir()
        (self.root / 'kernels' / 'cosf' / 'glibc.c').write_text('int y;\n')
        plan = builder.entry_plan(self.root, 'glibc', 'cosf', (1, 2))
        self.assertEqual([core for _m, _e, core in plan], ['kernels/cosf/glibc.c'] * 2)
        (self.root / 'kernels' / 'cosf' / 'glibc_m2.c').write_text('int z;\n')
        plan = builder.entry_plan(self.root, 'glibc', 'cosf', (1, 2))
        self.assertEqual([core for _m, _e, core in plan],
                         ['kernels/cosf/glibc.c', 'kernels/cosf/glibc_m2.c'])

    def test_function_first_layout_preferred(self):
        """``<fn>/<variant>-<fn>_m<L>.c`` 优先于 kernel-first 入口，且无 core。"""
        (self.root / 'cosf').mkdir()
        for lmul in (1, 2):
            (self.root / 'cosf' / f'glibc-cosf_m{lmul}.c').write_text('int x;\n')
        plan = builder.entry_plan(self.root, 'glibc', 'cosf', (1, 2))
        self.assertEqual([entry for _m, entry, _c in plan],
                         ['cosf/glibc-cosf_m1.c', 'cosf/glibc-cosf_m2.c'])
        self.assertEqual([core for _m, _e, core in plan], [None, None])

    def test_missing_entry_names_both_layouts(self):
        with self.assertRaises(ValueError) as caught:
            builder.entry_plan(self.root, 'glibc', 'cosf', (1,))
        self.assertIn('cosf/glibc-cosf_m1.c', str(caught.exception))
        self.assertIn('entries/cosf/glibc_m1.c', str(caught.exception))

    def test_output_must_be_new_and_outside_source(self):
        for lmul in (1,):
            (self.root / 'entries' / 'cosf' / f'glibc_m{lmul}.c').write_text('int x;\n')
        existing = Path(self.tmp.name) / 'out'
        existing.mkdir()
        with self.assertRaises(ValueError):
            builder.build(_args(self.root, existing, lmuls=(1,)))
        with self.assertRaises(ValueError):
            builder.build(_args(self.root, self.root / 'inside', lmuls=(1,)))


def _args(source, output, *, lmuls=(1,), support=(), variant='glibc', functions='cosf'):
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
        (self.root / 'entries' / 'cosf').mkdir(parents=True)
        (self.root / 'kernels' / 'common').mkdir(parents=True)
        # 一个合法入口：只导出请求格的 _ZGV1Nxv_cosf，并额外导出一个 fixed 入口。
        (self.root / 'entries' / 'cosf' / 'stub_m1.c').write_text(ENTRY, encoding='utf-8')

    def tearDown(self):
        self.tmp.cleanup()

    def test_missing_cell_symbol_is_named(self):
        """请求 m2 但归档里没有 _ZGV2Nxv_cosf：错误必须点名该符号。"""
        source = Path(self.tmp.name) / 'copy'
        shutil.copytree(self.root, source)
        (source / 'entries' / 'cosf' / 'stub_m2.c').write_text(ENTRY_M2_FIXED, encoding='utf-8')
        out = Path(self.tmp.name) / 'out-m2'
        with self.assertRaises(ValueError) as caught:
            builder.build(_args(source, out, lmuls=(1, 2), variant='stub'))
        self.assertIn('_ZGV2Nxv_cosf', str(caught.exception))

    def test_unrequested_lmul_cell_is_rejected(self):
        """请求 m1 的归档里出现未请求格的 _ZGV2Nxv_cosf：拒收，防止错格被测。"""
        source = Path(self.tmp.name) / 'copy2'
        shutil.copytree(self.root, source)
        (source / 'entries' / 'cosf' / 'stub_m1.c').write_text(ENTRY + ENTRY_M2,
                                                              encoding='utf-8')
        out = Path(self.tmp.name) / 'out-stray'
        with self.assertRaises(ValueError) as caught:
            builder.build(_args(source, out, lmuls=(1,), variant='stub'))
        self.assertIn('_ZGV2Nxv_cosf', str(caught.exception))

    def test_built_archive_exports_requested_cell(self):
        out = Path(self.tmp.name) / 'out-ok'
        builder.build(_args(self.root, out, lmuls=(1,), variant='stub'))
        self.assertTrue((out / 'libmvec-stub.a').is_file())
        manifest = (out / 'manifest.json').read_text()
        self.assertIn('_ZGV1Nxv_cosf', manifest)
        self.assertIn('[VARIANT_CC]'.replace('[', '').replace(']', ''), manifest)

    def test_requested_expf_cells_are_checked_by_symbol(self):
        """expf 走同一条按格符号校验：请求格必须存在，且必须带向量调用约定。"""
        root = Path(self.tmp.name) / 'expf-algo'
        (root / 'entries' / 'expf').mkdir(parents=True)
        (root / 'entries' / 'expf' / 'stub_m1.c').write_text(ENTRY_EXPF, encoding='utf-8')
        (root / 'entries' / 'expf' / 'stub_m2.c').write_text(ENTRY_EXPF_M2, encoding='utf-8')
        out = Path(self.tmp.name) / 'out-expf'
        builder.build(_args(root, out, lmuls=(1, 2), variant='stub', functions='expf'))
        manifest = json.loads((out / 'manifest.json').read_text(encoding='utf-8'))
        self.assertEqual(sorted(manifest['symbols']['expf']['cells']),
                         ['_ZGV1Nxv_expf', '_ZGV2Nxv_expf'])
        self.assertTrue((out / 'libmvec-stub.a').is_file())

    def test_wrong_function_exports_are_rejected_for_expf(self):
        """请求 expf 却只导出 cosf 符号：必须点名缺失的 _ZGV1Nxv_expf。"""
        root = Path(self.tmp.name) / 'wrong-fn'
        (root / 'entries' / 'expf').mkdir(parents=True)
        (root / 'entries' / 'expf' / 'stub_m1.c').write_text(ENTRY, encoding='utf-8')
        with self.assertRaises(ValueError) as caught:
            builder.build(_args(root, Path(self.tmp.name) / 'out-wrong',
                                lmuls=(1,), variant='stub', functions='expf'))
        self.assertIn('_ZGV1Nxv_expf', str(caught.exception))


# 最小可用入口：一个请求格 VLA 入口 + 一个同 TU 的 fixed 入口（模拟 glibc 变体）。
ENTRY = """#include <riscv_vector.h>
__attribute__((riscv_vector_cc)) vfloat32m1_t _ZGV1Nxv_cosf(vfloat32m1_t x) { return x; }
__attribute__((riscv_vector_cc)) vfloat32m1_t _ZGV1N4v_cosf(vfloat32m1_t x) { return x; }
"""
ENTRY_M2 = """#include <riscv_vector.h>
__attribute__((riscv_vector_cc)) vfloat32m2_t _ZGV2Nxv_cosf(vfloat32m2_t x) { return x; }
"""
# expf 的最小可用入口：只导出请求格 Nx 符号。
ENTRY_EXPF = """#include <riscv_vector.h>
__attribute__((riscv_vector_cc)) vfloat32m1_t _ZGV1Nxv_expf(vfloat32m1_t x) { return x; }
"""
ENTRY_EXPF_M2 = """#include <riscv_vector.h>
__attribute__((riscv_vector_cc)) vfloat32m2_t _ZGV2Nxv_expf(vfloat32m2_t x) { return x; }
"""
# m2 入口只导出 fixed 长度入口，没有请求格的 Nx 符号。
ENTRY_M2_FIXED = """#include <riscv_vector.h>
__attribute__((riscv_vector_cc)) vfloat32m2_t _ZGV2N4v_cosf(vfloat32m2_t x) { return x; }
int stub_m2_marker(void) { return 1; }
"""


# 源内共用常量表：``common/<variant>/*.c`` 自动编成 support 对象。
COMMON_TABLE = """const float stub_cosf_table[2] = {1.0f, 2.0f};
"""
ENTRY_COMMON = """#include <riscv_vector.h>
extern const float stub_cosf_table[2];
__attribute__((riscv_vector_cc)) vfloat32m1_t _ZGV1Nxv_cosf(vfloat32m1_t x)
{
  size_t vl = __riscv_vsetvlmax_e32m1();
  vfloat32m1_t k = __riscv_vfmv_v_f_f32m1(stub_cosf_table[0], vl);
  return __riscv_vfadd_vv_f32m1(x, k, vl);
}
"""


@unittest.skipIf(TOOLS is None, '需要本机 RV64 工具链才能编译对象')
class CommonSupportTests(unittest.TestCase):
    """``common/<variant>/*.c`` 是每源共用纯常量表单元，自动进 support 对象。"""

    def test_common_dir_is_compiled_as_support(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / 'algo-migration'
            (root / 'cosf').mkdir(parents=True)
            (root / 'common' / 'stub').mkdir(parents=True)
            (root / 'common' / 'stub' / 'stub-cosf-tables.c').write_text(
                COMMON_TABLE, encoding='utf-8')
            (root / 'cosf' / 'stub-cosf_m1.c').write_text(ENTRY_COMMON, encoding='utf-8')
            out = Path(tmp) / 'out'
            builder.build(_args(root, out, lmuls=(1,), variant='stub'))
            manifest = json.loads((out / 'manifest.json').read_text(encoding='utf-8'))
            self.assertEqual(manifest['support'], ['common/stub/stub-cosf-tables.c'])
            self.assertEqual(manifest['support_objects'], ['support-stub-cosf-tables.o'])
            self.assertEqual(manifest['members'][0], 'support-stub-cosf-tables.o')


class SplitGateTests(unittest.TestCase):
    """build.py 的组合门禁：不启动编译器也能判定的部分。"""

    def run_build(self, *argv):
        script = SCRIPT / 'build.py'
        with tempfile.TemporaryDirectory() as tmp:
            proc = subprocess.run([sys.executable, '-B', str(script), *argv],
                                  cwd=tmp, capture_output=True, text=True)
        return proc

    def base(self, **extra):
        argv = ['--prefix', str(GCC.parents[1]), '--output', 'out',
                '--data-dir', '.', '--case', 'cosf', '--profile', 'grid',
                '--lengths', '16', '--batches', '1', '--timing-repeat', '1',
                '--lto', '--direct-interface', 'nx', '--split-modes']
        for key, value in extra.items():
            argv += ['--' + key.replace('_', '-'), value]
        return argv

    def test_math_archive_with_split_is_f32_cells_only(self):
        proc = self.run_build(*[part for part in self.base() if part != 'cosf'] + [])
        self.assertNotEqual(proc.returncode, 0)   # 缺 --case 取值，任何非零即可
        for function in ('sin', 'log', 'atan'):
            argv = self.base()
            argv[argv.index('--case') + 1] = function
            argv += ['--math-archive', '/nonexistent/libmvec-candidate.a']
            proc = self.run_build(*argv)
            self.assertEqual(proc.returncode, 2, proc.stderr)
            self.assertIn('restricted to --case cosf/expf', proc.stderr)
        # cosf/expf both pass the combination gate and then fail on the missing
        # archive, not on the restriction.
        for function in ('cosf', 'expf'):
            argv = self.base()
            argv[argv.index('--case') + 1] = function
            argv += ['--math-archive', '/nonexistent/libmvec-candidate.a']
            proc = self.run_build(*argv)
            self.assertEqual(proc.returncode, 2, proc.stderr)
            self.assertIn('math archive does not exist', proc.stderr)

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


class SingleModePlanTests(unittest.TestCase):
    """cosf 单模式 csv3 计划与单模式 CSV 解析。"""

    def manifest_case(self, function='cosf', mode='direct_m4'):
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

    def test_cosf_direct_m4_plan_is_accepted(self):
        for mode in ('direct_m1', 'direct_m2', 'direct_m4', 'direct_m8'):
            with self.subTest(mode=mode):
                plan = runner_common.expected_plan(self.manifest_case(mode=mode),
                                                  'performance', 'perf-cosf-' + mode)
                self.assertEqual(plan['modes'], [mode])
                self.assertEqual(plan['wire_format'], 'csv3')

    def test_unknown_single_mode_is_rejected(self):
        with self.assertRaises(runner_common.ManifestError):
            runner_common.expected_plan(self.manifest_case(mode='direct_m3'),
                                       'performance', 'perf-cosf-direct_m3')

    def test_two_modes_are_not_a_single_mode_plan(self):
        case = self.manifest_case()
        case['expected']['modes'] = ['direct_m1', 'direct_m4']
        case['expected']['order_policy'] = 'rotate-all-2'
        with self.assertRaises(runner_common.ManifestError):
            runner_common.expected_plan(case, 'performance', 'perf-cosf-pair')


if __name__ == '__main__':
    unittest.main()
