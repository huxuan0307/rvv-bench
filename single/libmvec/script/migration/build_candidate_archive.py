#!/usr/bin/env python3
"""Build one explicit replacement archive for a candidate vector-math source.

Purpose: the fast-iteration performance chain (``build.py --split-modes
--math-archive``) measures one cell per image, so every candidate source needs
its own archive per requested cell.  This builder takes a *coder worktree's*
``algo-migration`` tree as the source, snapshots it, compiles one translation
unit per (function, LMUL) cell, verifies the exported vector symbols, and
writes a self-describing ``manifest.json`` next to ``libmvec-<variant>.a``.

Layout contract (all paths relative to ``--source``):

  <fn>/<variant>-<fn>_m<L>.c       one self-contained translation unit per
                                   requested cell (function-first layout);
                                   preferred when present
  header/<variant>.h               optional per-source header: licence,
                                   provenance and the shared constant tables'
                                   extern declarations; included by the cells
  common/<variant>/*.c             optional per-source shared constant-table
                                   translation units (pure data only); every
                                   file is snapshotted and compiled once as a
                                   support object, then archived before the
                                   entry objects
  entries/<fn>/<variant>_m<L>.c    kernel-first layout, required when the
                                   function-first file is absent
  kernels/<fn>/<variant>_m<L>.c    optional per-cell core (preferred if present)
  kernels/<fn>/<variant>.c         optional shared core
  kernels/common/**                always snapshotted: entries include their
                                   headers by relative path
                                   (``../../kernels/common/...``)

Support objects: a candidate that references a constant table defined in
another translation unit passes it with `--support kernels/common/x.c`
(repeatable), and any `<source>/common/<variant>/*.c` file is picked up
automatically (per-source shared pure-data units).  Support objects are
compiled with the same flags (``-mrvv-max-lmul=m1``) and archived before the
entry objects; both are recorded in the manifest.

Symbol contract (VLA nomask cells): the archive must define exactly the
``_ZGV{L}Nxv_<fn>`` entries of the *requested* LMULs, each as a defined
``FUNC GLOBAL`` symbol carrying ``[VARIANT_CC]``.  Entries of an unrequested
LMUL are an error (wrong cell).  Everything else a translation unit exports
(fixed-length or masked entries of the same cell, internal helpers) is allowed
and only recorded.

Usage:
  build_candidate_archive.py --gcc <prefix>/bin/riscv64-unknown-linux-gnu-gcc \\
      --source <algo-migration dir> --variant glibc --functions cosf \\
      --lmuls 1,2,4,8 [--support kernels/common/sincosfvec_data.c] \\
      [--define SIXMATH_COLD_DISPATCH=1] --output <brand-new dir>
"""

import argparse
from collections import Counter
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from runner_common import identity, sha256, write_json  # noqa: E402

LMULS = (1, 2, 4, 8)
CELLS = ('vla-nomask', 'all')
# 已在 coder worktree 上验证 0 告警并可产出 [VARIANT_CC] 符号的编译选项。
FLAGS = ('-O2', '-march=rva23u64', '-mabi=lp64d', '-mcmodel=medany',
         '-mrvv-vector-bits=scalable',
         '-frounding-math', '-ftrapping-math', '-fno-math-errno', '-fno-common',
         '-Wall')
# 只快照这些子树：入口、核心、以及入口按相对路径引用的公共头/常量表。
SNAPSHOT_DIRS = ('entries', 'kernels')


def lmuls_arg(text):
    values = []
    for field in text.split(','):
        field = field.strip()
        if not field.isdigit() or int(field) not in LMULS:
            raise argparse.ArgumentTypeError('lmuls 只能由 1,2,4,8 组成')
        values.append(int(field))
    if not values or len(set(values)) != len(values):
        raise argparse.ArgumentTypeError('lmuls 必须是非空且不重复的列表')
    return tuple(sorted(values))


def define_arg(text):
    name, sep, value = text.partition('=')
    if not sep or not name or any(char.isspace() for char in text):
        raise argparse.ArgumentTypeError('--define 需要 K=V 且不含空白')
    return name, value


def cell_symbols(function, lmuls):
    return {lmul: f'_ZGV{lmul}Nxv_{function}' for lmul in lmuls}


def entry_plan(source, variant, function, lmuls):
    """{'cells': [(lmul, entry_rel, core_rel|None)], 'support': [...]}"""
    cells = []
    for lmul in lmuls:
        self_contained = f'{function}/{variant}-{function}_m{lmul}.c'
        if (source / self_contained).is_file():
            cells.append((lmul, self_contained, None))
            continue
        entry = f'entries/{function}/{variant}_m{lmul}.c'
        if not (source / entry).is_file():
            raise ValueError(f'缺少入口翻译单元：{self_contained} 或 {entry}')
        per_cell = f'kernels/{function}/{variant}_m{lmul}.c'
        shared = f'kernels/{function}/{variant}.c'
        core = per_cell if (source / per_cell).is_file() else (
            shared if (source / shared).is_file() else None)
        cells.append((lmul, entry, core))
    return cells


def verify_exports(nm_text, readelf_text, function, lmuls):
    """Per requested cell: exactly one defined VARIANT_CC _ZGV{L}Nxv symbol.

    Extra exports of the same translation unit (fixed-length or masked entries,
    internal helpers) are allowed and returned for the manifest; an Nx entry of
    a *different* LMUL is rejected so a mis-built archive cannot be measured as
    the wrong cell.
    """
    exports = Counter(re.findall(r'^\s*[0-9a-fA-F]+\s+([A-Za-z])\s+(\S+)$',
                                 nm_text, re.M))
    wanted = cell_symbols(function, lmuls)
    detail = {}
    for lmul, symbol in wanted.items():
        defined = sum(count for (kind, name), count in exports.items()
                      if name == symbol and kind in ('T', 'W'))
        if defined != 1:
            raise ValueError(f'归档里 {symbol} 的定义次数为 {defined}（必须是 1）')
        lines = [line for line in readelf_text.splitlines()
                 if line.split() and line.split()[-1] == symbol]
        if len(lines) != 1:
            raise ValueError(f'ELF 里 {symbol} 的属性行数为 {len(lines)}（必须是 1）')
        parts = lines[0].split()
        if parts[3:5] != ['FUNC', 'GLOBAL'] or parts[-2] == 'UND' or '[VARIANT_CC]' not in parts:
            raise ValueError(f'{symbol} 不是带向量调用约定的已定义全局函数：'
                             f'{lines[0].strip()}')
        detail[symbol] = 'FUNC GLOBAL defined [VARIANT_CC]'
    for other in LMULS:
        if other in lmuls:
            continue
        stray = f'_ZGV{other}Nxv_{function}'
        if any(name == stray for _kind, name in exports):
            raise ValueError(f'归档里出现了未请求格 {stray}（LMUL{other}），'
                             '不能把它当作请求格测量')
    others = sorted(name for _kind, name in exports
                    if name not in wanted.values())
    return detail, others


def build(args):
    cc = args.gcc.expanduser().absolute()
    if not cc.name.endswith('-gcc'):
        raise ValueError('--gcc 必须指向带 target 前缀的 GCC')
    stem = cc.name.removesuffix('gcc')
    tools = {'gcc': cc, **{name: cc.with_name(stem + name)
                          for name in ('ar', 'gcc-nm', 'readelf')}}
    for path in tools.values():
        if not path.is_file() or not os.access(path, os.X_OK):
            raise ValueError(f'工具不存在或不可执行：{path}')
    tool_ids = {name: identity(path) for name, path in tools.items()}
    source_dir = args.source.expanduser().resolve()
    if not source_dir.is_dir():
        raise ValueError(f'--source 不是目录：{source_dir}')
    functions = [name.strip() for name in args.functions.split(',') if name.strip()]
    if len(set(functions)) != len(functions) or not functions:
        raise ValueError('--functions 必须是非空且不重复的列表')
    cells = {fn: entry_plan(source_dir, args.variant, fn, args.lmuls) for fn in functions}
    support_files = []
    common_dir = source_dir / 'common' / args.variant
    if common_dir.is_dir():
        support_files.extend(sorted(
            path.relative_to(source_dir).as_posix() for path in common_dir.glob('*.c')))
    for support in args.support:
        if not (source_dir / support).is_file():
            raise ValueError(f'--support 不是 --source 下的文件：{support}')
        rel = Path(support).as_posix()
        if rel not in support_files:
            support_files.append(rel)

    snapshot_dirs = list(SNAPSHOT_DIRS)
    for extra in ('header', 'common', *functions):
        if (source_dir / extra).is_dir() and extra not in snapshot_dirs:
            snapshot_dirs.append(extra)
    snapshot_files = {}
    for directory in snapshot_dirs:
        for path in sorted((source_dir / directory).rglob('*')):
            if path.is_file():
                snapshot_files[path.relative_to(source_dir).as_posix()] = path
    if not snapshot_files:
        raise ValueError(f'--source 下没有 {"/".join(snapshot_dirs)} 内容')
    for name in ('README.md', 'COPYING.LIB'):
        if (source_dir / name).is_file():
            snapshot_files[name] = source_dir / name
    hashes = {rel: sha256(path) for rel, path in snapshot_files.items()}
    builder_sha = sha256(__file__)

    out = args.output.expanduser().resolve()
    if args.output.is_symlink() or out.exists() or out.is_relative_to(source_dir):
        raise ValueError('output 必须是源码目录之外的全新目录')
    out.mkdir(parents=True, exist_ok=False)
    snap, logs, scratch = (out / name for name in ('source', 'logs', 'scratch'))
    for path in (snap, logs, scratch):
        path.mkdir()
    for rel, path in snapshot_files.items():
        dest = snap / rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, dest)
        if sha256(dest) != hashes[rel]:
            raise ValueError(f'源快照哈希不符：{rel}')
    env = os.environ.copy()
    env.update(LC_ALL='C', TMPDIR=str(scratch), TMP=str(scratch), TEMP=str(scratch))
    commands = []
    defines = [f'-D{name}={value}' for name, value in args.define]

    def run(label, *argv):
        argv = list(map(str, argv))
        with (logs / (label + '.stdout')).open('xb') as stdout, \
             (logs / (label + '.stderr')).open('xb') as stderr:
            process = subprocess.run(argv, cwd=out, env=env, stdout=stdout, stderr=stderr)
        commands.append({'label': label, 'argv': argv, 'rc': process.returncode})
        if process.returncode:
            raise ValueError(f'{label} 退出 {process.returncode}；见 {logs / (label + ".stderr")}')
        return (logs / (label + '.stdout')).read_text()

    if not run('target', cc, '-dumpmachine').strip().startswith('riscv64-'):
        raise ValueError('--gcc 不是 RV64 编译器')
    version = run('gcc-version', cc, '--version').splitlines()[0]
    for name in ('as', 'cc1'):
        text = run('gcc-' + name, cc, '-print-prog-name=' + name).strip()
        path = text if Path(text).is_absolute() else shutil.which(text, path=env.get('PATH'))
        if path is None:
            raise ValueError(f'无法定位 GCC 子程序：{text}')
        tool_ids[name] = identity(path)

    def compile_one(label, rel, flags, expect=()):
        obj = out / (label + '.o')
        required = {snap / rel, *(snap / item for item in expect)}

        def deps(suffix):
            text = run(label + '-' + suffix, cc, *flags, '-M', '-MT', obj.name,
                       snap / rel)
            from build_oldarchive import dependency_paths
            paths = dependency_paths(text, out)
            # 工具链 sysroot 头在快照之外是正常的；但编译绝不能读回未快照的源码树。
            if not required <= set(paths) or any(
                    p.is_relative_to(source_dir) for p in paths):
                raise ValueError(f'编译依赖未绑定快照：{label}')
            return {str(p): sha256(p) for p in paths}

        before = deps('deps-before')
        run(label + '-compile', cc, *flags, '-c', snap / rel, '-o', obj)
        if deps('deps-after') != before:
            raise ValueError(f'编译期间依赖变化：{label}')
        return obj, before

    objects = []
    dependencies = {}
    core_choice = {}
    for function in functions:
        for lmul, entry_rel, core_rel in cells[function]:
            label = f'{function}_m{lmul}'
            flags = list(FLAGS) + [f'-mrvv-max-lmul=m{lmul}'] + defines
            obj, before = compile_one(
                label, entry_rel, flags,
                expect=[item for item in (core_rel,) if item])
            objects.append(obj)
            dependencies[obj.name] = before
            core_choice[label] = core_rel
    support_objects = []
    for support in support_files:
        rel = Path(support).as_posix()
        label = 'support-' + Path(rel).stem
        flags = list(FLAGS) + ['-mrvv-max-lmul=m1'] + defines
        obj, before = compile_one(label, rel, flags)
        dependencies[obj.name] = before
        support_objects.append(obj)
    archive = out / f'libmvec-{args.variant}.a'
    members = support_objects + objects
    run('archive', tools['ar'], 'rcsD', archive, *members)
    if run('members', tools['ar'], 't', archive).splitlines() != [p.name for p in members]:
        raise ValueError('归档成员或顺序不符')
    symbols = run('exports', tools['gcc-nm'], '-g', '--defined-only', archive)
    attrs = run('attributes', tools['readelf'], '-W', '-s', archive)
    cell_detail = {}
    cells_wanted = args.lmuls
    for function in functions:
        detail, others = verify_exports(symbols, attrs, function, cells_wanted)
        cell_detail[function] = {'cells': detail, 'other_exports': others}
    for rel, digest in hashes.items():
        if sha256(snapshot_files[rel]) != digest or sha256(snap / rel) != digest:
            raise ValueError(f'构建期间源码或快照发生变化：{rel}')
    if sha256(__file__) != builder_sha or any(
            sha256(info['realpath']) != info['sha256'] for info in tool_ids.values()):
        raise ValueError('构建期间工具或脚本发生变化')
    info = identity(archive)
    write_json(out / 'manifest.json', {
        'schema_version': 1, 'suite': 'libmvec-candidate', 'status': 'built',
        'variant': args.variant, 'source': str(source_dir),
        'functions': functions, 'lmuls': list(args.lmuls), 'cells': args.cells,
        'lto': False, 'flags': list(FLAGS), 'defines': dict(args.define),
        'support': list(support_files),
        'core_units': core_choice,
        'archive': info, 'members': [p.name for p in members],
        'objects': {p.name: sha256(p) for p in members},
        'support_objects': [p.name for p in support_objects],
        'builder_sha256': builder_sha, 'sources': hashes, 'tools': tool_ids,
        'gcc_version': version, 'symbols': cell_detail, 'commands': commands,
        'dependencies': dependencies,
    })
    print(f'ARCHIVE={archive}\nSHA256={info["sha256"]}')


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--variant', required=True,
                        help='候选来源名（自由字符串，例如 glibc）')
    parser.add_argument('--source', required=True, type=Path,
                        help='coder worktree 的 algo-migration 目录')
    parser.add_argument('--functions', default='cosf',
                        help='逗号分隔的函数名（默认 cosf）')
    parser.add_argument('--lmuls', default='1,2,4,8', type=lmuls_arg,
                        help='请求的 LMUL 格（默认 1,2,4,8）')
    parser.add_argument('--cells', default='vla-nomask', choices=CELLS,
                        help='vla-nomask：每格一个字长无关的 _ZGV{L}Nxv 入口（默认）')
    parser.add_argument('--support', action='append', default=[],
                        metavar='REL',
                        help='额外编译进归档的支撑翻译单元（相对 --source，可重复）')
    parser.add_argument('--define', action='append', default=[], type=define_arg,
                        metavar='K=V',
                        help='透传 -DK=V（可重复，例如 SIXMATH_COLD_DISPATCH=1）')
    parser.add_argument('--gcc', required=True, type=Path,
                        help='带 target 前缀的 RV64 GCC 路径')
    parser.add_argument('--output', required=True, type=Path,
                        help='全新的归档输出目录')
    try:
        build(parser.parse_args(argv))
    except (OSError, ValueError) as exc:
        print(f'ARCHIVE_REJECTED {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
