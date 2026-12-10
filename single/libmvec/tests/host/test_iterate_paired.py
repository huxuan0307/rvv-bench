"""快速迭代流水线的主机回归：档位参数、门限判定与汇总口径；不运行目标。"""
import csv
import io
import sys
import tempfile
import threading
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[2] / 'script'
sys.path.insert(0, str(SCRIPT / 'latency'))
sys.path.insert(0, str(SCRIPT))
import iterate_paired as pipeline  # noqa: E402
import function_registry as registry  # noqa: E402

PAIRED = registry.PAIRED_FUNCTIONS
FUNCTION = registry.role('paired')
PEER = registry.role('paired_peer')
THIRD = next(name for name in PAIRED if name not in (FUNCTION, PEER))
THREE = ','.join((FUNCTION, THIRD, PEER))


class ProfileTests(unittest.TestCase):
    def required(self, *extra):
        return ['--prefix', 'toolchain', '--data-dir', 'corpus', '--emu', 'gsim',
                '--reference', 'nemu.so', '--dramsim3-ini', 'dram.ini',
                '--output', '20261205-000000-paired', *extra]

    def test_jobs_default_for_paired_measurement(self):
        required = self.required('--functions', FUNCTION)
        self.assertEqual(pipeline.parse_args(required).jobs, 64)
        self.assertEqual(pipeline.parse_args(required).timeout, '24h')
        self.assertEqual(pipeline.parse_args([*required, '--jobs', '96']).jobs, 96)

    def test_dramsim3_config_is_optional_with_repo_default(self):
        # 省略 --dramsim3-ini 时解析结果留空，由 main 填入随仓库分发的 DDR4 配置。
        argv = self.required('--functions', FUNCTION)
        index = argv.index('--dramsim3-ini')
        del argv[index:index + 2]
        self.assertIsNone(pipeline.parse_args(argv).dramsim3_ini)
        self.assertTrue(pipeline.DEFAULT_DRAM_INI.is_file())

    def test_functions_are_required_and_selected_explicitly(self):
        # 用户要求：两入口的 --functions 都必填，省略在参数解析期失败，
        # 不隐式落到任何已注册函数。
        with redirect_stderr(io.StringIO()) as err, self.assertRaises(SystemExit):
            pipeline.parse_args(self.required())
        self.assertIn('--functions', err.getvalue())
        for function in (FUNCTION, PEER):
            self.assertEqual(pipeline.parse_args(
                self.required('--functions', function)).functions, function)

    def run_main(self, functions):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp) / 'out'
            argv = self.required('--functions', functions)
            argv[argv.index('--output') + 1] = str(out)
            with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()), \
                    self.assertRaises(SystemExit) as caught:
                pipeline.main(argv)
            return caught.exception, out

    def test_empty_or_unknown_functions_fail_before_creating_output(self):
        # `--functions ''` / `' , '` 不能形成零单元的空成功结果。
        for value in ('', ' , '):
            error, out = self.run_main(value)
            self.assertIn('--functions 不能为空', str(error))
            self.assertFalse(out.exists())
        error, _ = self.run_main(FUNCTION + ',sqrt')
        self.assertIn('unknown function(s): [\'sqrt\']', str(error))
        # 重复名会让同一 (函数, 探针) 并发写同一镜像，必须在落盘前拒绝。
        error, out = self.run_main(FUNCTION + ',' + FUNCTION)
        self.assertIn('--functions 不能重复', str(error))
        self.assertFalse(out.exists())

    def test_fast_keeps_protocol_windows(self):
        # fast 只压窗口长度，稳态窗口数与协议门限不变；R 交给构建器自校准。
        fast = pipeline.PROFILES['fast']
        self.assertEqual(fast['rounds'], 8)
        self.assertEqual(fast['k'], '1')
        self.assertEqual(fast['streams'], '1')
        self.assertEqual(fast['timing_repeat'], 'auto')

    def test_full_matches_accepted_protocol(self):
        full = pipeline.PROFILES['full']
        self.assertEqual(full['rounds'], 8)
        self.assertEqual(full['k'], '1,2')
        self.assertEqual(full['timing_repeat'], 'auto')

    def test_profile_flags_are_forwarded(self):
        flags = pipeline.profile_flags('fast')
        self.assertEqual(flags[flags.index('--paired-k') + 1], '1')
        self.assertEqual(flags[flags.index('--rounds') + 1], '8')
        self.assertEqual(flags[flags.index('--timing-repeat') + 1], 'auto')
        full = pipeline.profile_flags('full')
        self.assertEqual(full[full.index('--timing-repeat') + 1], 'auto')
        self.assertEqual(full[full.index('--paired-k') + 1], '1,2')


class ConcurrencyTests(unittest.TestCase):
    def run_batch(self, jobs, units, worker):
        required = ['--prefix', 'toolchain', '--data-dir', 'corpus', '--emu', 'gsim',
                    '--reference', 'nemu.so', '--dramsim3-ini', 'dram.ini']
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp) / '20200101-000000-paired-test'
            stdout = io.StringIO()
            argv = [*required, '--output', str(out), '--jobs', str(jobs),
                    '--functions', units, '--probes', 'm1_scalable_unmasked']
            with (patch.object(pipeline, 'build_image', side_effect=lambda a, o, f, p:
                               {'function': f, 'probe': p}),
                  patch.object(pipeline, 'nemu_precheck'),
                  patch.object(pipeline, 'run_gsim', side_effect=worker),
                  patch.object(pipeline, 'analyse', return_value=[]),
                  redirect_stdout(stdout)):
                self.assertEqual(pipeline.main(argv), 0)
            with (out / 'concurrency.tsv').open(newline='', encoding='utf-8') as stream:
                cells, = csv.DictReader(stream, delimiter='\t')
            self.assertGreater(float(cells['wall_seconds']), 0)
            message = 'PEAK_CONCURRENCY ' + ' '.join(f'{key}={value}' for key, value in cells.items())
            self.assertEqual(stdout.getvalue().splitlines().count(message), 1)
            return tuple(int(cells[key]) for key in ('pool', 'tasks', 'peak'))

    def test_single_unit_uses_one_worker_at_default_capacity(self):
        self.assertEqual(self.run_batch(64, PEER, lambda a, o, u: u), (64, 1, 1))

    def test_peak_counts_running_workers_and_excludes_queued_work(self):
        barrier = threading.Barrier(2, timeout=3)

        def worker(a, o, unit):
            if unit['function'] in {FUNCTION, THIRD}:
                barrier.wait()
            return unit

        self.assertEqual(self.run_batch(2, THREE, worker), (2, 3, 2))
        self.assertEqual(self.run_batch(1, THREE, lambda a, o, u: u), (1, 3, 1))

    def test_failed_worker_does_not_publish_concurrency(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            args = type('Args', (), {'jobs': 64})()
            stdout = io.StringIO()
            with (patch.object(pipeline, 'run_gsim', side_effect=RuntimeError('GSIM failed')),
                  redirect_stdout(stdout), self.assertRaisesRegex(RuntimeError, 'GSIM failed')):
                pipeline.measure_gsim(args, out, [{'function': 'sqrt'}])
            self.assertFalse((out / 'concurrency.tsv').exists())
            self.assertNotIn('PEAK_CONCURRENCY', stdout.getvalue())


def row(**overrides):
    base = dict(function='sin', probe='m1_auto_unmasked', case='sin|m1|auto|unmasked',
                K='1', R='6', steady_windows='5', min_window_cycles='34819',
                mean_window_cycles='34820.0',
                mean_cycles_per_call='90.67708333333333',
                sample_cv='0.0017', quality='eligible')
    base.update(overrides)
    return base


class GateTests(unittest.TestCase):
    def test_eligible_row_passes(self):
        self.assertEqual(pipeline.gate(row()), 'ok')

    def test_short_window_is_rejected(self):
        # R=4 档实测 exp 的窗口只有 17.2k，必须被门限拦住。
        self.assertIn('窗口', pipeline.gate(row(min_window_cycles='17211')))

    def test_quality_flag_is_rejected(self):
        self.assertIn('quality', pipeline.gate(row(quality='short-window')))

    def test_cv_is_rejected(self):
        self.assertIn('CV', pipeline.gate(row(sample_cv='0.03')))

    def test_steady_window_floor(self):
        self.assertIn('稳态窗口', pipeline.gate(row(steady_windows='3')))


if __name__ == '__main__':
    unittest.main()
