#!/usr/bin/env python3
"""直接入口输出采集：七函数全量五 frm 观察/限额 RNE，四函数 Nx 限额 RNE，
以及按需（opt-in）的 cosf/expf/logf f32 VLA 单格采集（语料来自冻结精度语料头）。

cosf/expf/logf 单格模式与其它函数分开：采集语料顺序、sample_id、期望 lane 数由
冻结语料头、按函数注册的数组名/入口符号与 COP 决定；输出 lanes.csv.gz /
coverage.csv / COMPLETE.csv 直接满足 script/accuracy/mpfr_accuracy.py
--cell-gate 的消费契约（judge 仍独立现算 MPFR 真值，不读 collector 的 ref，
空 ref 不写零）。cosf 附加语料目录内的 manifest 与语义表；expf/logf 各自复用既有
expf-unit.h / logf-unit.h 语料与 tests/unit/batch01_unit.c 冻结语义输入（judge 用
--semantics 显式指定后者）。
"""
from __future__ import annotations
import argparse
import array
import csv
from contextlib import closing
import gzip
import hashlib
import itertools
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
HARNESS = HERE.parents[1]
ROOT = HARNESS.parents[1]
UNIT = HARNESS / 'tests/unit'
ABI = HARNESS / 'tests/abi'
RUNTIME = HARNESS / 'runtime'
# The baseline registers cosf only; all per-function lists come from the one
# registry module instead of being copied into this collector.
sys.path.insert(0, str(HERE.parent))
from function_registry import (  # noqa: E402
    ACCURACY_CELL_FUNCTIONS,
    ACCURACY_EXTRA_FUNCTIONS,
    ACCURACY_LEGACY_FUNCTIONS,
)
FUNCTIONS = ACCURACY_LEGACY_FUNCTIONS
# Migrated four-function path: Nx m1/m2 only, fixed 1024-sample MPFR oracle
# headers pinned with the same b013a71 SHA256 values as mpfr_accuracy.py.
EXTRA_FUNCTIONS = ACCURACY_EXTRA_FUNCTIONS
# Opt-in f32 VLA Nx cells (cosf, expf, logf).  The installed archive exports only
# `_ZGV{m}Nxv_<fn>` (variable Nx, unmasked), so a cell is
# (interface=Nx, LMUL in --lmuls, mask=unmasked) and masked or fixed-N cells
# are rejected instead of being silently skipped.
CELL_FUNCTIONS = ACCURACY_CELL_FUNCTIONS
# Functions whose cell capture goes through the frozen f32 oracle header.
CELL_CAPTURE_FUNCTIONS = ACCURACY_CELL_FUNCTIONS
# Functions whose cell capture also carries the executable directed/ABI hard
# gate (RA_DIRECTED records + directed.csv).  cosf keeps its historical capture
# shape and never defines RA_ABI_GATE, so it stays out of this set.
CELL_DIRECTED_FUNCTIONS = ('expf', 'logf')
CELL_LMULS = (1, 2, 4, 8)
CELL_SEMANTICS = 'cosf-semantics.h'
# Corpus-shipped semantic tables: only cosf ships one.  expf/logf reuse the
# frozen unit-corpus table in tests/unit/batch01_unit.c (the collector snapshots
# it).
CELL_CORPUS_SEMANTICS = {'cosf': CELL_SEMANTICS}
# Fixed semantic probe grid for cell runs: one input broadcast across every
# lane (so a call's aggregated fflags belong to that input) x the four
# entering-VL states.
CELL_SEMANTIC_MIXED = 1
CELL_SEMANTIC_IVS = 4
# Per-function cell knobs: the frozen count macro, the input/reference array
# names and the four Nx entry symbols the probe calls.
CELL_SPEC = {
 'cosf': dict(count='COSF_ACCURACY_COUNT', x='input_bits', ref='reference_bits',
              sym=tuple('_ZGV%dNxv_cosf' % lmul for lmul in CELL_LMULS)),
 'expf': dict(count='UNIT_COUNT', x='unit_input', ref='unit_reference',
              sym=tuple('_ZGV%dNxv_expf' % lmul for lmul in CELL_LMULS)),
 'logf': dict(count='UNIT_COUNT', x='unit_input', ref='unit_reference',
              sym=tuple('_ZGV%dNxv_logf' % lmul for lmul in CELL_LMULS)),
}
CELL_COVERAGE_FIELDS = ('function', 'interface', 'lmul', 'mask', 'segment',
                        'expected_calls', 'observed_calls', 'expected_lanes',
                        'observed_lanes', 'status')
# f32 单格（expf/logf）的 directed 硬门记录写独立 directed.csv，不进入 lanes.csv。
DIRECTED_FIELDS = ('function', 'interface', 'lmul', 'tag', 'case_id', 'n',
                   'incoming_vl', 'flags', 'errno', 'preset', 'payload')
# 与 tests/accuracy/rounding_accuracy.c 的 directed_named[] 严格一致的具名位型
# 和顺序；这里只锁定 VLEN=128 的正式目标（每个 LMUL 的 n=4*lmul）。
CELL_DIRECTED_NAMED = (
 ('pos_zero', 0x00000000), ('neg_zero', 0x80000000),
 ('pos_inf', 0x7f800000), ('neg_inf', 0xff800000),
 ('qnan', 0x7fc00000), ('qnan_payload', 0x7fc00123), ('neg_qnan', 0xffc00001),
 ('snan', 0x7f800001), ('snan_payload', 0x7f801234), ('neg_snan', 0xff800123),
 ('one', 0x3f800000), ('neg_one', 0xbf800000),
 ('min_subnormal', 0x00000001), ('neg_min_subnormal', 0x80000001),
 ('max_subnormal', 0x007fffff), ('min_normal', 0x00800000),
 ('normal_two', 0x40000000), ('neg_normal_two', 0xc0000000),
 ('exp_below_overflow', 0x42b17217), ('exp_at_overflow', 0x42b17218),
 ('exp_of_max', 0x7f7fffff),
 ('exp_uf_low', 0xc2cff1b4), ('exp_uf_high', 0xc2d00000),
 ('exp_min_normal_hi', 0xc2aeac4f), ('exp_min_normal_lo', 0xc2aeac50),
 ('exp_uf_zero', 0xc2cff1b5),
 ('exp_b0_region', 0x42b00000), ('exp_neg_b0_region', 0xc2b00000))
CELL_DIRECTED_MIXED = ('mixed_named', 'mixed_named_reverse')


def directed_contract_cases(lmul):
 # case_id -> (tag, expected x bits); 具名 broadcast 后接正向/反向 mixed。
 n = 4 * lmul
 cases = [(tag, [bits] * n) for tag, bits in CELL_DIRECTED_NAMED]
 count = len(CELL_DIRECTED_NAMED)
 cases.append((CELL_DIRECTED_MIXED[0],
               [CELL_DIRECTED_NAMED[i % count][1] for i in range(n)]))
 cases.append((CELL_DIRECTED_MIXED[1],
               [CELL_DIRECTED_NAMED[count - 1 - (i % count)][1] for i in range(n)]))
 return n, cases
ALL_FUNCTIONS = FUNCTIONS + EXTRA_FUNCTIONS + CELL_FUNCTIONS
BINARY_FUNCTIONS = ()
FIXTURES = {
 # Frozen cosf accuracy corpus (materialize_precision_corpus.py output, copied
 # into tests/accuracy/oracles and shipped beside its manifest and SHA256SUMS).
 # limit=0: the historic encoding-step predicate is not defined here; the MPFR
 # RNE truth gate consumes the lanes instead.
 'cosf': ('cosf-accuracy-corpus.h',8192,0,'b45403b56fe43888ce42de3b88fe63a5345b5b709d407fd1817b2c8d45ba1376'),
 # Frozen expf unit corpus: the legitimate existing fixture of the legacy expf
 # accuracy chain (same name, count and SHA256 as the pre-existing freeze).
 # limit=2 is the fixture's own historic reference tolerance.
 'expf': ('expf-unit.h',100608,2,'d70e24909b2b1d2203e5d382b9643a427f90cc58f2747232b0fc81b334538106'),
 # Frozen logf unit corpus: same unit-header contract and 2-ULP reference
 # tolerance as the expf fixture.
 'logf': ('logf-unit.h',100608,2,'83f24f3f6b2458961d01851f691a22d4a1eb85b52a0d64e2af00e78f9fa41325')}
LENGTHS = (1,2,3,4,5,7,8,9,15,16,17,31,65,129,257)
MAX_INSTR = 1_000_000_000
NEMU_NUMBER = r'(?:[0-9]+|[0-9]{1,3}(?:,[0-9]{3})+)'
GOOD = re.compile(r'(?m)^.*\bnemu:\s+HIT GOOD TRAP\s+at pc\s*=\s*0x[0-9a-fA-F]+\s*$')
ANSI = re.compile(r'\x1b\[[0-9;]*m')
BAD = ('HIT BAD TRAP','HIT CRITICAL ERROR','DIFFTEST ERROR','difftest check failed','NEMU exit with bad state',
       'NEMU stopped when running')
# 仅匹配明确的独立诊断词，避免把路径、字段名和十六进制载荷误当成错误。
FATAL = re.compile(r'(?i)(?<![a-z0-9_./-])(?:error|fatal|assert(?:ion|ed)?|abort(?:ed)?|panic|timeout|timed[ -]out|segmentation fault)(?![a-z0-9_])')
FAILED = re.compile(r'(?i)(?<![a-z0-9_./-])(?:failed(?![a-z0-9_])(?!=0(?:\s|$))|fail(?![a-z0-9_])|failure(?![a-z0-9_]))')
DATE = re.compile(r'\d{8}[-_]\d{4,6}')
LANE_FIELDS = ('function','interface','lmul','sample_id','frm','x_bits','z_bits','y_bits','ref_bits','rne_ref_ulp')
GROUP_FIELDS = ('function','interface','lmul','frm','kind','group_id','n','emitted','incoming_vl','frm_after','flags','errno','mask_mode')
COMMAND_FIELDS = ('label','command','cwd','status','stdout','stderr','tmpdir','timeout_seconds','wall_ns','stdout_bytes','stdout_sha256','stderr_bytes','stderr_sha256')
EXEC_FIELDS = ('function','max_instr','guest_instructions','nemu_host_us','wall_ns','uart_bytes')
ID_FIELDS = ('role','path','sha256','snapshot')


def sha(path):
 h=hashlib.sha256()
 with Path(path).open('rb') as f:
  for b in iter(lambda:f.read(1024*1024),b''): h.update(b)
 return h.hexdigest()


def require_archive(path, role):
 with Path(path).open('rb') as stream:
  if stream.read(8)!=b'!<arch>\n':
   raise ValueError(f'{role} 必须是真实静态归档，不接受链接脚本或 thin archive: {path}')


def csv_write(path, fields, rows):
 with Path(path).open('x',newline='',encoding='utf-8') as f:
  w=csv.DictWriter(f,fieldnames=fields); w.writeheader(); w.writerows(rows)


def selected(text):
 fs=text.split(',')
 if not fs or len(set(fs))!=len(fs) or not set(fs)<=set(ALL_FUNCTIONS): raise ValueError('函数必须是不重复的七函数或四函数子集')
 return fs


def array_names(fn):
 if fn in CELL_CAPTURE_FUNCTIONS:
  spec=CELL_SPEC[fn]; return (spec['x'],None,spec['ref'])
 if fn in ('sin','cos'): return ('trig_unit_input',None,'trig_unit_'+fn)
 if fn=='pow': return ('powvec_unit_x','powvec_unit_z','powvec_unit_reference')
 if fn in EXTRA_FUNCTIONS:
  return ('input_bits','second_bits' if fn=='atan2' else None,'reference_bits')
 return ('unit_input',None,'unit_reference')


def oracle(headers,fn):
 name,count,limit,digest=FIXTURES[fn]; path=Path(headers)/name
 if not path.is_file() or sha(path)!=digest: raise ValueError(f'{fn}: 冻结 oracle SHA 不符: {path}')
 text=path.read_text(encoding='ascii')
 values=[]
 width=32 if fn in ('logf','expf')+CELL_FUNCTIONS else 64
 for name in array_names(fn):
  if name is None: values.append(None); continue
  m=re.search(r'\b'+re.escape(name)+r'\s*\[[^]]+\]\s*=\s*\{(.*?)\};',text,re.S)
  if not m: raise ValueError(f'缺少 oracle 数组 {name}')
  tokens=re.findall(r'0x[0-9a-fA-F]+|\b[0-9]+\b',m[1])
  vals=array.array('I' if width==32 else 'Q',(int(s,0) for s in tokens))
  if len(vals)!=count: raise ValueError(f'{fn} {name} 数量不符: {len(vals)} != {count}')
  values.append(vals)
 return values


def semantics(fn,source=None):
 if fn in CELL_CORPUS_SEMANTICS:
  # The frozen table lives beside the corpus so the corpus directory is
  # self-contained; the repository copy is byte-identical.
  path=Path(source) if source is not None else HARNESS/'tests/accuracy/oracles'/CELL_SEMANTICS
  if not path.is_file(): raise ValueError(f'{fn} 冻结语义表缺失: {path}（应与冻结精度语料头同目录）')
  text=path.read_text(encoding='utf-8')
  m=re.search(r'static const uint32_t\s+\w*semantic\w*\s*\[\s*\]\s*\[\s*2\s*\]\s*=\s*\{(.*?)\n\s*\};',text,re.S)
  if not m: raise ValueError(f'{fn} 语义表未找到')
  pairs=[(int(a,16),int(b,16)) for a,b in re.findall(r'\{\s*0x([0-9a-fA-F]+)[uU]?\s*,\s*0x([0-9a-fA-F]+)[uU]?\s*\}',m[1])]
  if not pairs or any(any(v<0 or v>=(1<<32) for v in p) for p in pairs):
   raise ValueError(f'{fn} 语义样本非法')
  return path,pairs
 if fn in EXTRA_FUNCTIONS:
  # Keep frozen semantic inputs independent of candidate implementations.
  path=Path(source) if source is not None else HARNESS/'tests/accuracy/oracles/semantic-f64.h'
  text=path.read_text(encoding='utf-8')
  if fn=='atan2':
   m=re.search(r'static const uint64_t pairs\[\]\[2\]\s*=\s*\{(.*?)\n\s*\};',text,re.S)
   if not m: raise ValueError('atan2 语义表未找到')
   pairs=[(int(a,16),int(b,16)) for a,b in re.findall(r'\{\s*0x([0-9a-fA-F]+)ULL\s*,\s*0x([0-9a-fA-F]+)ULL\s*\}',m[1])]
  else:
   m=re.search(r'static const uint64_t special_bits\[\]\s*=\s*\{(.*?)\n\s*\};',text,re.S)
   if not m: raise ValueError(f'{fn} 语义表未找到')
   pairs=[(int(x,16),0) for x in re.findall(r'0x([0-9a-fA-F]+)ULL',m[1])]
  if not pairs or any(any(v<0 or v>=(1<<64) for v in p) for p in pairs):
   raise ValueError('四函数语义样本非法')
  return path,pairs
 if source is not None: path=Path(source)
 elif fn=='pow': path=UNIT/'powvec_target_unit.c'
 elif fn in ('sin','cos'): path=UNIT/'trigvec_unit.c'
 elif fn=='log': path=UNIT/'logvec_safe_unit.c'
 else: path=UNIT/'batch01_unit.c'
 text=path.read_text(encoding='utf-8')
 if fn=='pow':
  m=re.search(r'static const uint64_t sem\[\]\[2\]=\{(.*?)\n\};',text,re.S)
  if not m: raise ValueError('pow 语义表未找到')
  pairs=re.findall(r'\{([^{}]+)\}',m[1])
  raw=[p.split(',') for p in pairs]
 else:
  if fn in ('expf','logf'):
   part=text.split('#if SINGLE\nstatic const bits_t special[]=',1)[1].split('#else',1)[0].split('{',1)[1].split('};',1)[0]
  elif fn in ('exp','log'):
   part=text.split('#else\nstatic const bits_t special[]={',1)[1].split('};',1)[0]
  else:
   m=re.search(r'static const (?:uint64_t|bits_t) special\[\]=\{(.*?)\};',text,re.S)
   if not m: raise ValueError('语义表未找到')
   part=m[1]
  raw=[[s,'0'] for s in part.replace('\n','').split(',') if s.strip()]
 def integer(s):
  s=s.strip(); m=re.fullmatch(r'(0x[0-9a-fA-F]+|[0-9]+)[uUlL]*',s)
  if not m: raise ValueError(f'无法解析语义输入 {s}')
  return int(m[1],0)
 pairs=[tuple(integer(s) for s in pair) for pair in raw]
 if not pairs or any(len(p)!=2 or any(x<0 or x >= (1 << (32 if fn in ('expf','logf') else 64)) for x in p) for p in pairs):
  raise ValueError('语义样本非法')
 return path,pairs


def sample_count(fn,samples):
 total=FIXTURES[fn][1]
 if samples is None: return total
 if not 1<=samples<=total: raise ValueError(f'{fn}: --samples 必须在 1..{total}')
 return samples


def subset(corpus,count):
 total=len(corpus[0])
 if count==total: return corpus
 indices=[i*total//count for i in range(count)]
 return tuple(None if v is None else array.array(v.typecode,(v[i] for i in indices)) for v in corpus)


def semantic_source(headers,fn):
 # A frozen cell corpus ships its own semantic table; prefer it over the
 # repository copy so the run snapshot is the one the corpus README lists.
 name=CELL_CORPUS_SEMANTICS.get(fn)
 if name is not None:
  path=Path(headers)/name
  if path.is_file(): return path
 return None


def lmuls_mask(lmuls):
 return sum(1<<CELL_LMULS.index(lmul) for lmul in lmuls)


def parse_lmuls(text):
 values=[]
 for token in str(text).split(','):
  token=token.strip()
  if not token: raise ValueError('--lmuls 含空项')
  if not re.fullmatch(r'[0-9]+',token): raise ValueError(f'--lmuls 非法: {token}')
  value=int(token)
  if value not in CELL_LMULS: raise ValueError(f'--lmuls 只接受 1/2/4/8: {token}')
  if value in values: raise ValueError(f'--lmuls 重复: {token}')
  values.append(value)
 if not values: raise ValueError('--lmuls 为空')
 return tuple(values)


def cell_case_lines(fn,path,pairs,lmuls,samples):
 spec=CELL_SPEC[fn]
 lines=[f'#include "{path.resolve()}"',f'#define FN_TEXT "{fn}"','#define SINGLE 1','#define BINARY 0',
        '#define KIND 0','#define NX_ONLY 1','#define CANONICAL_VL 1',
        f'#define LMUL_BITS {lmuls_mask(lmuls)}u',
        f'#define SEMANTIC_MIXED {CELL_SEMANTIC_MIXED}',f'#define SEMANTIC_IVS {CELL_SEMANTIC_IVS}',
        f'#define ORACLE_COUNT {spec["count"]}',f'#define ORACLE_LIMIT {FIXTURES[fn][2]}',
        f'#define ORACLE_X {spec["x"]}',f'#define ORACLE_REF {spec["ref"]}']
 for i,name in enumerate(spec['sym']): lines.append(f'#define NX{i+1} {name}')
 if samples is not None: lines.append(f'#define SAMPLE_COUNT {samples}')
 # expf/logf 单格采集同时是实机可执行的契约硬门；cosf 保持历史采集形状。
 if fn in CELL_DIRECTED_FUNCTIONS: lines.append('#define RA_ABI_GATE 1')
 lines.append('static const uint32_t semantic[][2]={'+','.join('{0x%xU,0x%xU}'%pair for pair in pairs)+'};')
 return lines


def case_header(dest,headers,fn,samples=None,nx_only=False,lmuls=None):
 path=Path(headers)/FIXTURES[fn][0]
 if fn in CELL_CAPTURE_FUNCTIONS:
  if not nx_only: raise ValueError(f'{fn} 采集必须 --nx-only：该库只有 Nx 入口')
  if not lmuls: raise ValueError(f'{fn} 采集缺少 LMUL 列表')
  if samples is None: raise ValueError(f'{fn} 采集需要 --samples 限额 RNE')
  if any(c in str(path.resolve()) for c in ('"','\n','\\')): raise ValueError('oracle 路径不能安全写入 C 头')
  _,pairs=semantics(fn,semantic_source(headers,fn))
  lines=cell_case_lines(fn,path,pairs,lmuls,sample_count(fn,samples))
  Path(dest).write_text('\n'.join(lines)+'\n',encoding='ascii')
  return
 if any(c in str(path.resolve()) for c in ('"','\n','\\')): raise ValueError('oracle 路径不能安全写入 C 头')
 single=fn in ('expf','logf'); binary=fn in BINARY_FUNCTIONS; kind=1 if fn in ('sin','cos') else 0
 if fn in EXTRA_FUNCTIONS:
  count='DATA_COUNT'; limit='0'
 else:
  count='TRIG_UNIT_COUNT' if kind else 'POWVEC_UNIT_COUNT' if binary else 'UNIT_COUNT'
  limit='TRIG_UNIT_ULP_LIMIT' if kind else 'POWVEC_UNIT_ULP_LIMIT' if binary else 'UNIT_ULP_LIMIT' if fn=='log' else 'UNIT_LIMIT'
 xn,zn,rn=array_names(fn); suffix='vv' if binary else 'v'
 lines=[f'#include "{path.resolve()}"',f'#define FN_TEXT "{fn}"',f'#define SINGLE {int(single)}',f'#define BINARY {int(binary)}',f'#define KIND {kind}',
        f'#define NX_ONLY {int(nx_only)}',
        f'#define ORACLE_COUNT {count}',f'#define ORACLE_LIMIT {limit}',f'#define ORACLE_X {xn}',f'#define ORACLE_REF {rn}',
        f'#define NX1 _ZGV1Nx{suffix}_{fn}',f'#define NX2 _ZGV2Nx{suffix}_{fn}']
 if binary: lines.append(f'#define ORACLE_Z {zn}')
 if not nx_only: lines += [f'#define ARRAY1 {fn}vec_m1',f'#define ARRAY2 {fn}vec_m2']
 if samples is not None: lines.append(f'#define SAMPLE_COUNT {sample_count(fn,samples)}')
 lines.append('static const '+('uint32_t' if single else 'uint64_t')+' semantic[][2]={'+','.join('{0x%xULL,0x%xULL}'%p for p in pairs)+'};')
 Path(dest).write_text('\n'.join(lines)+'\n',encoding='ascii')


















# The target prints the real LMUL (1<<index) in every group record, so cell
# bookkeeping and the analyzer share one identity without a mapping table.


















def check_dirs(build,run):
 if build.exists() or run.exists() or build==run or build in run.parents or run in build.parents: raise ValueError('build-dir、run-dir 必须是互不包含的全新目录')
 if not DATE.search(run.name) or any('build' in p.lower() for p in run.parts): raise ValueError('run-dir 名必须含日期时间、路径不得包含 build')


def errno_offset(text):
 matches=re.findall(r'^[ \t]*\d+:[ \t]+([0-9a-fA-F]+)[ \t]+4[ \t]+TLS[ \t]+GLOBAL[ \t]+DEFAULT[ \t]+\d+[ \t]+errno[ \t]*$',text,re.M)
 if len(matches)!=1: raise ValueError('未找到唯一的 errno TLS 符号')
 return int(matches[0],16)


def run(args):
 fs=selected(args.functions); build=args.build_dir.resolve(); rd=args.run_dir.resolve(); check_dirs(build,rd)
 samples=args.samples
 extras=[f for f in fs if f in EXTRA_FUNCTIONS]
 cell_fs=[f for f in fs if f in CELL_FUNCTIONS]; lmuls=None
 if cell_fs:
  if len(fs)!=1: raise ValueError('f32 单格必须单独采集：--functions <函数>')
  if not args.nx_only: raise ValueError(f'{fs[0]} 采集需要 --nx-only（该库只有 Nx 入口）')
  if samples is None: raise ValueError(f'{fs[0]} 采集需要 --samples 限额 RNE')
  lmuls=parse_lmuls(args.lmuls)
 elif args.lmuls is not None: raise ValueError('--lmuls 只用于 f32 单格采集（cosf/expf/logf）')
 if args.nx_only and samples is None: raise ValueError('--nx-only 只用于 --samples 限额 RNE 采集')
 if extras and not args.nx_only: raise ValueError('四函数必须显式 --nx-only 且只采 Nx m1/m2')
 if args.nx_only and any(f not in EXTRA_FUNCTIONS+CELL_FUNCTIONS for f in fs):
  raise ValueError('--nx-only 当前只接 atan/atan2/acos/log10 和 cosf/expf/logf')
 if bool(args.nemu)==bool(args.build_only): raise ValueError('必须二选一：--build-only 或显式 --nemu')
 if args.nemu and (not args.timeout or args.timeout<=0 or not args.max_instr or not 1<=args.max_instr<=MAX_INSTR):
  raise ValueError(f'NEMU 运行需要正 --timeout 和 1..{MAX_INSTR} --max-instr（本次总预算）')
 gcc=args.gcc.resolve(); archive=args.archive.resolve(); libm=args.scalar_libm.resolve(); headers=args.headers_dir.resolve()
 inputs=[gcc,archive,libm]+([args.nemu.resolve()] if args.nemu else [])
 if any(not p.is_file() for p in inputs): raise ValueError('工具或库文件不存在')
 require_archive(archive,'--archive'); require_archive(libm,'--scalar-libm')
 if archive.samefile(libm): raise ValueError('向量库和标量 libm 必须是不同的归档')
 for f in fs:
  sample_count(f,samples); oracle(headers,f); semantics(f,semantic_source(headers,f))
 build.mkdir(parents=True); rd.mkdir(parents=True); logs=rd/'logs'; logs.mkdir(); tmp=rd/'tmp'; tmp.mkdir(); stage=rd/'staging'; stage.mkdir(); snapshots=rd/'snapshot'; snapshots.mkdir()
 cmds=[]; ids=[]
 def update(name,fields,rows):
  with tempfile.NamedTemporaryFile('w',newline='',encoding='utf-8',dir=rd,delete=False,prefix=name+'.',suffix='.partial') as f:
   w=csv.DictWriter(f,fieldnames=fields);w.writeheader();w.writerows(rows); p=Path(f.name)
  p.replace(rd/name)
 def identify(role,path):
  p=Path(path).resolve();digest=sha(p);snap=''
  # 保存执行依赖源码、oracle、数学 archive 和最终构件，外部工具/系统库保留哈希。
  stored={'archive','observer','source','tests','readme','probe','runtime','runtime-impl','runtime-header','tls-anchor','tls-linker','linker','am','klib','execution'}
  if role in stored or role.startswith(('semantic-','oracle-','case-','elf-','binary-')):
   d=snapshots/role;d.mkdir();target=d/p.name;shutil.copyfile(p,target)
   if sha(target)!=digest: raise ValueError(f'快照哈希不符: {role}')
   snap=str(target)
  ids.append(dict(role=role,path=str(p),sha256=digest,snapshot=snap));update('identities.csv',ID_FIELDS,ids)
 def command(label,argv,timeout=120):
  argv=list(map(str,argv)); out=logs/(label+'.stdout');err=logs/(label+'.stderr'); t=tmp/label;t.mkdir()
  env=os.environ.copy();env.update(TMPDIR=str(t),TMP=str(t),TEMP=str(t),LC_ALL='C')
  row=dict(label=label,command=shlex.join(argv),cwd=str(rd),status='running',stdout=str(out),stderr=str(err),tmpdir=str(t),timeout_seconds=str(timeout),
           wall_ns='',stdout_bytes='',stdout_sha256='',stderr_bytes='',stderr_sha256='');cmds.append(row);update('commands.csv',COMMAND_FIELDS,cmds)
  start=time.monotonic_ns()
  try:
   with out.open('x') as o,err.open('x') as e:
    try: row['status']=str(subprocess.run(argv,cwd=rd,env=env,stdout=o,stderr=e,timeout=timeout).returncode)
    except subprocess.TimeoutExpired: row['status']='timeout'
    except OSError as exc: row['status']='launch-error';print(exc,file=e)
  finally:
   row['wall_ns']=str(time.monotonic_ns()-start)
   if row['status']=='running': row['status']='interrupted'
   for name,path in (('stdout',out),('stderr',err)):
    if path.is_file(): row[name+'_bytes']=str(path.stat().st_size);row[name+'_sha256']=sha(path)
   update('commands.csv',COMMAND_FIELDS,cmds)
  if row['status']!='0': raise RuntimeError(f'{label} 状态 {row["status"]}；详见 {err}')
  return out.read_text(encoding='utf-8',errors='replace') if not label.startswith('nemu-') else ''
 def query(flag): return command('query-'+flag.removeprefix('-').replace('=','-').replace('.','-'),[gcc,flag]).strip()
 objcopy=Path(query('-print-prog-name=objcopy'));readelf=Path(query('-print-prog-name=readelf'))
 libc=Path(query('-print-file-name=libc.a'));libgcc=Path(query('-print-file-name=libgcc.a'))
 deps=[('gcc',gcc),('archive',archive),('scalar-libm',libm),('objcopy',objcopy),('readelf',readelf),('libc',libc),('libgcc',libgcc),
       ('observer',HERE/'rounding_accuracy.py'),('source',HARNESS/'tests/accuracy/rounding_accuracy.c'),('tests',HARNESS/'tests/host/test_rounding_accuracy.py'),('readme',HARNESS/'tests/README.md'),('probe',ABI/'nx_probe.S'),
       ('runtime',ROOT/'single/common/am_runtime.c'),('runtime-impl',ROOT/'autovec/av_runtime.c'),('runtime-header',ROOT/'autovec/av_runtime.h'),
       ('tls-anchor',RUNTIME/'tls_anchor.c'),('tls-linker',RUNTIME/'tls-safe.ld'),('linker',ROOT/'thirdparty/link.ld'),
       ('am',ROOT/'thirdparty/am-riscv64-xs.a'),('klib',ROOT/'thirdparty/klib-riscv64-xs.a')]
 if args.nemu: deps.append(('nemu',args.nemu.resolve()))
 for f in fs: deps += [('oracle-'+f,headers/FIXTURES[f][0]),('semantic-'+f,semantics(f,semantic_source(headers,f))[0] or headers/FIXTURES[f][0])]
 for role,path in deps: identify(role,path)
 plan_fields=('role','functions','build_only','headers_dir','samples','max_instr','nx_only','lmuls')
 plan_row=dict(role=args.role,functions=','.join(fs),build_only=int(args.build_only),headers_dir=str(headers),
               samples=samples,max_instr=args.max_instr if args.nemu else '',nx_only=int(args.nx_only),
               lmuls='' if lmuls is None else ','.join(str(lmul) for lmul in lmuls))
 csv_write(rd/'plan.csv',plan_fields,[plan_row])
 common=['-O2','-g','-march=rva23u64','-mabi=lp64d','-mcmodel=medany','-fno-pie','-fno-stack-protector','-fno-lto',
         '-mrvv-vector-bits=scalable','-fno-fast-math','-frounding-math','-ffp-contract=off','-fno-tree-vectorize','-fno-tree-slp-vectorize','-fno-builtin']
 def cc(label,src,dest,extra=()): command(label,[gcc,*common,*extra,'-c',src,'-o',dest])
 cc('runtime',ROOT/'single/common/am_runtime.c',build/'runtime.o',['-ffreestanding','-I'+str(HARNESS)])
 cc('tls-anchor',RUNTIME/'tls_anchor.c',build/'tls_anchor.o');cc('nx-probe',ABI/'nx_probe.S',build/'nx_probe.o')
 remaining=args.max_instr; executions=[]
 update('execution.csv',EXEC_FIELDS,executions)
 for f in fs:
  d=build/f;d.mkdir()
  case_header(d/'rounding_case.h',headers,f,samples,nx_only=args.nx_only,lmuls=lmuls)
  identify('case-'+f,d/'rounding_case.h')
  elf=d/'accuracy.elf';binary=d/'accuracy.bin'
  def compile_driver(label,offset):
   cc(label,HARNESS/'tests/accuracy/rounding_accuracy.c',d/'driver.o',['-I'+str(d),'-DERRNO_TLS_OFFSET='+str(offset)])
  def link(label):
   command(label,[gcc,*common,'-nostdlib','-static','-no-pie',d/'driver.o',build/'nx_probe.o',archive,build/'runtime.o',build/'tls_anchor.o',
    '-Wl,--wrap=_trm_init','-Wl,--build-id=none','-T',RUNTIME/'tls-safe.ld','-T',ROOT/'thirdparty/link.ld','-Wl,-Map='+str(d/'accuracy.map'),
    ROOT/'thirdparty/am-riscv64-xs.a','-Wl,--start-group',ROOT/'thirdparty/klib-riscv64-xs.a',libm,libc,libgcc,'-Wl,--end-group','-o',elf])
  def offset_from_elf(label):
   return errno_offset(command(label,[readelf,'-W','-s',elf]))
  compile_driver('driver-discover-'+f,0);link('link-discover-'+f)
  offset=offset_from_elf('tls-discover-'+f)
  compile_driver('driver-'+f,offset);link('link-'+f)
  if offset_from_elf('tls-final-'+f)!=offset: raise ValueError(f'{f}: 两次链接的 errno TLS 偏移不一致')
  command('objcopy-'+f,[objcopy,'-S','--set-section-flags','.bss=alloc,contents','-O','binary',elf,binary])
  staged=stage/(f+'.bin');shutil.copyfile(binary,staged)
  if sha(binary)!=sha(staged): raise ValueError('staging 哈希不符')
  for role,p in [('elf-'+f,elf),('binary-'+f,binary),('staged-'+f,staged)]: identify(role,p)
  if args.nemu:
   if remaining<=0: raise ValueError('NEMU 总预算已耗尽，不启动后续镜像')
   command('nemu-'+f,[args.nemu.resolve(),'-b','--max-instr='+str(remaining),staged],timeout=args.timeout)
   _,execution=clean_status(rd,f,ids,cmds,remaining)
   executions.append(execution)
   update('execution.csv',EXEC_FIELDS,executions)
   remaining-=execution['guest_instructions']
 update('execution.csv',EXEC_FIELDS,executions)
 identify('execution',rd/'execution.csv')
 for row in ids:
  if sha(row['path'])!=row['sha256'] or (row['snapshot'] and sha(row['snapshot'])!=row['sha256']):
   raise ValueError(f'输入、构件或快照改变: {row["path"]}')
 print('仅构建，未仿真；不是测试通过' if args.build_only else 'NEMU 进程已结束；仍须使用 analyze 核验完整记录与 GOOD TRAP')


def expected_groups(fn,iface,m,vlenb,corpus,sem,oracle_count=None,semantic_mixed=2,semantic_ivs=4,cells=False):
 xs,zs,_=corpus; count=len(xs); width=4 if fn in ('logf','expf')+CELL_FUNCTIONS else 8
 full=m*vlenb//width; p=li=0
 total=count if oracle_count is None else oracle_count
 split=(115422*count+total-1)//total if fn=='pow' else 0
 while p<count:
  if iface==0: n=full
  elif fn in ('sin','cos'): n=min(257,count-p)
  elif fn=='pow':
   n=min(257,count-p)
   if p<split<p+n: n=split-p
  else: n=min(LENGTHS[li%len(LENGTHS)],count-p)
  emit=min(n,count-p)
  # Cell collection enters with the full VL so every emitted lane is active;
  # the legacy path keeps the historical rotating entering-vl states.
  incoming=0 if iface else (full if cells else (0,1,full-1,full)[li%4])
  values=[(xs[min(j,count-1)],zs[min(j,count-1)] if zs is not None else 0) for j in range(p,p+n)]
  yield ('C',p,n,emit,incoming,values)
  p+=emit;li+=1
 ns=len(sem)
 if iface==0:
  for mixed in range(semantic_mixed):
   for s in range(ns):
    for iv,incoming in enumerate((0,1,full-1,full)[:semantic_ivs]):
     yield ('S',(mixed*ns+s)*4+iv,full,full,incoming,[sem[(s+i)%ns if mixed else s] for i in range(full)])
 else:
  for s in range(ns): yield ('S',s,1,1,0,[sem[s]])
  yield ('S',ns,ns,ns,0,sem)


def fpclass(v,width):
 sign=1<<(width-1); magnitude=v & (sign-1)
 inf=0x7f800000 if width==32 else 0x7ff0000000000000
 if magnitude>inf: return 'nan'
 if magnitude==inf: return 'neg_inf' if v&sign else 'pos_inf'
 if magnitude==0: return 'neg_zero' if v&sign else 'pos_zero'
 return 'finite_nonzero'


def finite(v,width):
 return fpclass(v,width) in ('finite_nonzero','neg_zero','pos_zero')


def ordered(v,width):
 sign=1<<(width-1);return ((~v)&((1<<width)-1)) if v&sign else v|sign


def distance(got,ref,width):
 if not finite(got,width) or not finite(ref,width): return None
 return abs(ordered(got,width)-ordered(ref,width))


def gate_exceeded(fn,iface,got,ref,width,limit):
 # Exact reproduction of the individual historic value predicate, not flags,
 # canaries, fallback policy, or the full gate's acceptance decision.
 if iface=='Nx' or fn=='pow':
  a=got & ((1<<(width-1))-1); b=ref & ((1<<(width-1))-1)
  inf=0x7f800000 if width==32 else 0x7ff0000000000000
  if b>inf: return a<=inf
  if b==inf or b==0: return got!=ref
 return abs(ordered(got,width)-ordered(ref,width))>limit


def fatal_line(line):
 return (line.startswith('RA_ERROR') or any(x.lower() in line.lower() for x in BAD)
         or FATAL.search(line) is not None or FAILED.search(line) is not None)


def identity_path(row,rd):
 snapshot=row.get('snapshot','')
 if snapshot:
  path=Path(snapshot).resolve()
  if rd/'snapshot' not in path.parents: raise ValueError('快照路径越界')
 else: path=Path(row['path'])
 if sha(path)!=row['sha256']: raise ValueError(f'身份哈希变化: {row["role"]}')
 return path


def check_observer(expected):
 # 分析和比较必须由与 run 快照完全相同的脚本执行，而非只检查归档副本。
 if not re.fullmatch(r'[0-9a-f]{64}',expected) or sha(Path(__file__))!=expected:
  raise ValueError('当前执行脚本与 run 记录的 observer SHA 不符')


def check_streams(row):
 for name in ('stdout','stderr'):
  p=Path(row[name])
  if not re.fullmatch(r'\d+',row.get(name+'_bytes','')) or p.stat().st_size!=int(row[name+'_bytes']) or sha(p)!=row.get(name+'_sha256'):
   raise ValueError(f'{row["label"]} {name} 长度或 SHA 不符')


def nemu_stats(text,cap):
 traps=list(GOOD.finditer(text))
 if len(traps)!=1 or any(fatal_line(line) for line in text.splitlines()) or re.search(r'(?m)^RA_',text):
  raise ValueError('NEMU stdout 没有唯一真实 GOOD TRAP，或混入 UART/错误/限额停止')
 def statistic(name,unit=''):
  lines=[line for line in text.splitlines() if name in line]
  after=text[traps[0].end():]
  if len(lines)!=1 or lines[0] not in after.splitlines():
   raise ValueError(f'NEMU 缺少唯一真实统计: {name}')
  m=re.fullmatch(r'(?:\[[^\r\n]*\][ \t]+)?'+name+r'[ \t]*=[ \t]*('+NEMU_NUMBER+r')'+unit+r'[ \t]*',lines[0])
  if m is None:
   raise ValueError(f'NEMU 统计格式非法: {name}')
  return int(m[1].replace(',',''))
 guest=statistic('total guest instructions')
 if not 0<guest<cap: raise ValueError(f'NEMU 指令统计不在 (0, {cap}) 内: {guest}')
 return guest,statistic('host time spent',r'[ \t]+us')


def clean_status(rd,fn,ids,commands,cap):
 for row in ids: identity_path(row,rd)
 def identity(role):
  rows=[r for r in ids if r['role']==role]
  if len(rows)!=1: raise ValueError(f'身份缺失或重复: {role}')
  return rows[0]
 binary,staged=identity('binary-'+fn),identity('staged-'+fn)
 identity('elf-'+fn);identity('archive');nemu=identity('nemu')
 if binary['sha256']!=staged['sha256']: raise ValueError('binary/staging 身份不一致')
 matches=[r for r in commands if r.get('label')=='nemu-'+fn]
 if len(matches)!=1 or matches[0]['status']!='0': raise ValueError(f'{fn}: NEMU 缺少唯一真实 rc=0 记录')
 row=matches[0];check_streams(row);argv=shlex.split(row['command'])
 if not 1<=cap<=MAX_INSTR or len(argv)!=4 or Path(argv[0]).resolve()!=Path(nemu['path']) or argv[1:3]!=['-b',f'--max-instr={cap}'] or Path(argv[3]).resolve()!=Path(staged['path']):
  raise ValueError(f'{fn}: NEMU 命令与身份不符')
 if Path(row['cwd']).resolve()!=rd or Path(row['stdout']).resolve()!=rd/'logs'/('nemu-'+fn+'.stdout') or Path(row['stderr']).resolve()!=rd/'logs'/('nemu-'+fn+'.stderr') or Path(row['tmpdir']).resolve()!=rd/'tmp'/('nemu-'+fn):
  raise ValueError('NEMU cwd、输出或 TMP 不属于本次运行')
 out=ANSI.sub('',Path(row['stdout']).read_text(encoding='utf-8',errors='replace'))
 guest,host_us=nemu_stats(out,cap)
 if not re.fullmatch(r'[1-9][0-9]*',row.get('wall_ns','')): raise ValueError('NEMU 墙钟时间缺失或非法')
 return Path(row['stderr']),dict(function=fn,max_instr=cap,guest_instructions=guest,
                                nemu_host_us=host_us,wall_ns=int(row['wall_ns']),uart_bytes=int(row['stderr_bytes']))


def checked_tls(rd,fn,ids,commands):
 def exactly_one(seq):
  if len(seq)!=1: raise ValueError('TLS 工具、ELF 或 readelf 命令缺失/重复')
  return seq[0]
 readelf=exactly_one([r for r in ids if r['role']=='readelf'])
 elf=exactly_one([r for r in ids if r['role']=='elf-'+fn])
 row=exactly_one([r for r in commands if r['label']=='tls-final-'+fn])
 argv=shlex.split(row['command'])
 if row['status']!='0' or len(argv)!=4 or Path(argv[0]).resolve()!=Path(readelf['path']) or argv[1:3]!=['-W','-s'] or Path(argv[3]).resolve()!=Path(elf['path']):
  raise ValueError('最终 ELF 的 readelf 命令或状态不符')
 if Path(row['cwd']).resolve()!=rd or Path(row['stdout']).resolve()!=rd/'logs'/('tls-final-'+fn+'.stdout'):
  raise ValueError('最终 ELF 的 readelf 输出位置不符')
 check_streams(row)
 return errno_offset(Path(row['stdout']).read_text(encoding='utf-8'))


def records(path):
 with path.open(encoding='utf-8',errors='strict',newline='') as stream:
  for raw in stream:
   if raw.endswith('\r\n'): body=raw[:-2]
   elif raw.endswith('\n'): body=raw[:-1]
   else: body=raw
   line=ANSI.sub('',body)
   if fatal_line(line): raise ValueError('NEMU stderr 含致命标记: '+line[:200])
   if line.startswith('RA_'):
    if not raw.endswith('\n') or '\r' in body: raise ValueError('目标记录缺少 LF 或包含额外 CR')
    yield line


def get_record(it,prefix):
 try: line=next(it)
 except StopIteration: raise ValueError(f'目标输出被截断，缺少 {prefix}') from None
 parts=line.split()
 if not parts or parts[0]!=prefix: raise ValueError(f'记录类型不符，期望 {prefix}: {line[:160]}')
 return parts


def parse_group(parts,fn,iface,m,rm,spec,corpus,width):
 # 14-field record, shared with the f32 cell path:
 # iface lmul frm mask_mode kind id n emit incoming after err flags payload
 if len(parts)!=14: raise ValueError('目标 group 字段数不符')
 kind,id_,n,emit,incoming,inputs=spec
 try:
  observed=(int(parts[1]),int(parts[2]),int(parts[3]),int(parts[4]),parts[5],int(parts[6]),int(parts[7]),int(parts[8]),int(parts[9]))
  after,err,flags=int(parts[10]),int(parts[11]),int(parts[12])
 except ValueError: raise ValueError('group 整数字段非法') from None
 if observed!=(iface,m,rm,0,kind,id_,n,emit,incoming) or after!=rm or not 0<=flags<=31:
  raise ValueError(f'group 次序、n、输入数量或 frm 不符: {observed}, expected={spec[:5]}, rm={rm}')
 digits=width//4; binary=fn in BINARY_FUNCTIONS;stride=digits*(3 if binary else 2); payload=parts[13]
 if len(payload)!=stride*n or len(inputs)!=n or not re.fullmatch('[0-9a-f]+',payload): raise ValueError('目标位串长度不符、截断或非法')
 ys=[]
 for i,(wantx,wantz) in enumerate(inputs):
  chunk=payload[i*stride:(i+1)*stride]; x=int(chunk[:digits],16)
  z=int(chunk[digits:2*digits],16) if binary else 0
  y=int(chunk[-digits:],16)
  if (x,z)!=(wantx,wantz): raise ValueError(f'{fn}: {kind}{id_}:{i} 输入位不符')
  if i<emit: ys.append(y)
 row=dict(function=fn,interface='Nx' if iface==0 else 'array',lmul=m,frm=rm,kind=kind,group_id=id_,n=n,emitted=emit,incoming_vl=incoming,frm_after=after,flags=flags,errno=err,mask_mode=0)
 return row,ys








def parse_directed(parts, fn):
 # RA_DIRECTED tag lmul id n incoming flags errno preset payload
 if len(parts) != 10:
  raise ValueError('目标 directed 字段数不符')
 if fn not in CELL_DIRECTED_FUNCTIONS:
  raise ValueError('directed 记录只属于 f32 单格函数（expf/logf）')
 tag=parts[1]
 if not re.fullmatch(r'[a-z][a-z0-9_]*', tag):
  raise ValueError('目标 directed 标签非法: ' + tag[:40])
 try:
  lmul,case_id,n,incoming,flags,err,preset=map(int,parts[2:9])
 except ValueError:
  raise ValueError('目标 directed 整数字段非法') from None
 if lmul not in CELL_LMULS:
  raise ValueError('目标 directed 的 LMUL 非法')
 want_n, contract = directed_contract_cases(lmul)
 if n != want_n or incoming != want_n:
  raise ValueError(f'目标 directed 的 n/incoming_vl 必须等于 4*LMUL={want_n}')
 if not 0 <= case_id < len(contract):
  raise ValueError('目标 directed 的 case_id 越界')
 # 固定 RNE 与 sticky NV|DZ 预设的版本标识；改档必须同时改判真值器。
 if not 0 <= flags <= 31 or not 0 <= preset <= 31 or preset != 24:
  raise ValueError('目标 directed flags/preset 非法或不是 NV|DZ 预设')
 payload=parts[9];digits=8
 if len(payload) != 2*digits*n or not re.fullmatch('[0-9a-f]+', payload):
  raise ValueError('目标 directed 位串长度不符、截断或非法')
 xs=[];ys=[]
 for i in range(n):
  xs.append(int(payload[i*2*digits:(i*2+1)*digits],16))
  ys.append(int(payload[(i*2+1)*digits:(i*2+2)*digits],16))
 want_tag, want_x = contract[case_id]
 if tag != want_tag:
  raise ValueError(f'目标 directed case_id={case_id} 的 tag 应为 {want_tag}，实际 {tag}')
 if xs != want_x:
  raise ValueError(f'目标 directed case_id={case_id} 的输入位型/顺序偏离融合 directed 契约')
 return dict(function=fn,interface='Nx',lmul=lmul,tag=tag,case_id=case_id,n=n,
             incoming_vl=incoming,flags=flags,errno=err,preset=preset,payload=payload,
             x_bits=xs,y_bits=ys)


def analyze_function(fn,path,headers,lane_writer,group_writer,stats,pairs,expected_tls,semantic_source=None,samples=None,nx_only=False,coverage_rows=None,lmuls=None,directed_rows=None):
 # 发生错误时立刻关闭持有 UART 文件的生成器，避免 NFS .nfs 临时文件残留。
 with closing(records(path)) as it:
  return _analyze_function(fn,it,headers,lane_writer,group_writer,stats,pairs,expected_tls,semantic_source,samples,nx_only,lmuls,coverage_rows,directed_rows)


def _analyze_function(fn,it,headers,lane_writer,group_writer,stats,pairs,expected_tls,semantic_source,samples,nx_only=False,lmuls=None,coverage_rows=None,directed_rows=None):
 corpus=subset(oracle(headers,fn),sample_count(fn,samples));_,sem=semantics(fn,semantic_source)
 width=32 if fn in ('expf','logf')+CELL_FUNCTIONS else 64; digits=width//4
 modes=range(1 if samples is not None else 5)
 # Cell collection is opt-in through --lmuls: without it the same function can
 # still be analyzed on the generic nine-column path (the caller passes lmuls
 # only for a cell capture or a cell plan).
 cell=bool(lmuls) and fn in CELL_FUNCTIONS
 if cell:
  if not lmuls: raise ValueError(f'{fn} 分析缺少 LMUL 列表')
  if list(modes)!=list(range(1)): raise ValueError(f'{fn} 单格采集只允许 RNE（--samples）')
  if (CELL_SEMANTIC_MIXED,CELL_SEMANTIC_IVS)!=(1,4) or not sem: raise ValueError(f'{fn} 语义表或探针档位不符')
 tls=get_record(it,'RA_TLS')
 if len(tls)!=8 or tls[1]!=fn: raise ValueError('TLS 记录缺失或函数不符')
 try: tp,base,anchor,anchor_value,actual,reported=map(int,tls[2:])
 except ValueError: raise ValueError('TLS 记录非整数') from None
 if not (tp==base==anchor and base>0 and anchor_value==1 and actual==reported==expected_tls):
  raise ValueError('TLS 基址、anchor 或 errno 偏移与最终 ELF 不符')
 config=get_record(it,'RA_CONFIG')
 if len(config)!=6 or config[1]!=fn: raise ValueError('目标配置缺失或函数不符')
 try: vlenb,count,ns,limit=map(int,config[2:])
 except ValueError: raise ValueError('目标配置非整数') from None
 if vlenb<16 or vlenb>2048 or vlenb&(vlenb-1) or 2*vlenb//(width//8)>512 or (count,ns,limit)!=(len(corpus[0]),len(sem),FIXTURES[fn][2]):
  raise ValueError('VLEN、数量、语义数量或阈值与冻结配置不符')
 total_groups=total_values=0
 for iface in range(1 if nx_only else 2):
  for m in (lmuls if cell else (1,2)):
   runs=[];semantic_samples=None;counted=dict(calls=0,lanes=0,sem_calls=0)
   for rm in modes:
    values=array.array('I' if width==32 else 'Q'); special=[];descriptors=[]
    for spec in expected_groups(fn,iface,m,vlenb,corpus,sem,FIXTURES[fn][1],
                                CELL_SEMANTIC_MIXED if cell else 2,
                                CELL_SEMANTIC_IVS if cell else 4,cell):
     row,ys=parse_group(get_record(it,'RA_GROUP'),fn,iface,m,rm,spec,corpus,width)
     group_writer.writerow(row);total_groups+=1
     # Only corpus groups produce lanes.csv rows; semantic groups write
     # their own samples (S rows), so they must not inflate the lane
     # count that coverage compares with expected_lanes.
     if spec[0]=='C': total_values+=len(ys)
     if spec[0]=='C': values.extend(ys)
     else:
      counted['sem_calls']+=1
      for i,(x,z) in enumerate(spec[5]):
       descriptors.append((f'S{spec[1]}:{i}',x,z));special.append(ys[i])
     if spec[0]=='C': counted['calls']+=1;counted['lanes']+=len(ys)
    if len(values)!=count: raise ValueError('corpus 行数不符')
    if semantic_samples is None: semantic_samples=descriptors
    elif descriptors!=semantic_samples: raise ValueError('语义五模式输入组不一致')
    runs.append((values,special))
   interface='Nx' if iface==0 else 'array'; refs=corpus[2]
   if cell and coverage_rows is not None:
    # width is in bits here; the driver computes lanes as vlenb/sizeof(real_t).
    full=m*vlenb//(width//8);sample_n=len(corpus[0]);mode_n=len(modes)
    want_calls=-(-sample_n//full)*mode_n;want_lanes=sample_n*mode_n
    want_sem=len(sem)*CELL_SEMANTIC_MIXED*CELL_SEMANTIC_IVS*mode_n
    for segment,expected,observed,unit in (('corpus_calls',want_calls,counted['calls'],''),
        ('corpus_lanes',want_lanes,counted['lanes'],''),
        ('semantic_calls',want_sem,counted['sem_calls'],'')):
     coverage_rows.append(dict(function=fn,interface=interface,lmul=str(m),mask='unmasked',
        segment=segment,expected_calls=str(expected),observed_calls=str(observed),
        expected_lanes=str(want_lanes if segment=='corpus_lanes' else 0),
        observed_lanes=str(counted['lanes'] if segment=='corpus_lanes' else 0),
        status='complete' if expected==observed else 'fail'))
   counters=[dict(function=fn,interface=interface,lmul=m,frm=rm,n=count,finite_n=0,nonfinite_n=0,
       exact_bits=0,sum_ulp=0,max_ulp=0,ulp0=0,ulp1=0,ulp2=0,ulp3=0,ulp4plus=0,historic_predicate_exceeded=0,
       ref_pos_zero=0,ref_neg_zero=0,ref_pos_inf=0,ref_neg_inf=0,ref_nan=0,
       got_pos_zero=0,got_neg_zero=0,got_pos_inf=0,got_neg_inf=0,got_nan=0,
       zero_ref_exact_bits=0,inf_ref_exact_bits=0,nan_ref_exact_bits=0,nan_ref_got_nan=0) for rm in modes]
   compar=[dict(function=fn,interface=interface,lmul=m,frm=rm,paired_finite=0,closer_to_rne_reference=0,
       equal_distance=0,farther_from_rne_reference=0,nonfinite_unpaired=0) for rm in modes[1:]]
   for i in range(count):
    x=corpus[0][i];z=corpus[1][i] if corpus[1] is not None else None
    ref=refs[i] if refs is not None else None
    ds=[]
    for rm,(ys,_) in enumerate(runs):
     y=ys[i]
     d=distance(y,ref,width);ds.append(d);c=counters[rm]
     c['exact_bits']+=int(y==ref);c['historic_predicate_exceeded']+=int(gate_exceeded(fn,interface,y,ref,width,limit))
     rc,gc=fpclass(ref,width),fpclass(y,width)
     if rc!='finite_nonzero': c['ref_'+rc]+=1
     if gc!='finite_nonzero': c['got_'+gc]+=1
     if rc in ('pos_zero','neg_zero'): c['zero_ref_exact_bits']+=int(y==ref)
     if rc in ('pos_inf','neg_inf'): c['inf_ref_exact_bits']+=int(y==ref)
     if rc=='nan': c['nan_ref_exact_bits']+=int(y==ref);c['nan_ref_got_nan']+=int(gc=='nan')
     if d is None: c['nonfinite_n']+=1
     else:
      c['finite_n']+=1;c['sum_ulp']+=d;c['max_ulp']=max(c['max_ulp'],d);c['ulp'+str(d) if d<4 else 'ulp4plus']+=1
     lane_writer.writerow((fn,interface,m,'C'+str(i),rm,f'{x:0{digits}x}',f'{z:0{digits}x}' if z is not None else '',f'{y:0{digits}x}',f'{ref:0{digits}x}', '' if d is None else d))
    for rm in modes[1:]:
     c=compar[rm-1];a,b=ds[0],ds[rm]
     if a is None or b is None: c['nonfinite_unpaired']+=1
     else:
      c['paired_finite']+=1;c['closer_to_rne_reference']+=int(b<a);c['equal_distance']+=int(b==a);c['farther_from_rne_reference']+=int(b>a)
   for i,(sid,x,z) in enumerate(semantic_samples):
    for rm,(_,ys) in enumerate(runs):
     lane_writer.writerow((fn,interface,m,sid,rm,f'{x:0{digits}x}',f'{z:0{digits}x}' if fn in BINARY_FUNCTIONS else '',f'{ys[i]:0{digits}x}','',''))
   for c in counters:
    c['mean_ulp']=format(c['sum_ulp']/c['finite_n'],'.9g') if c['finite_n'] else ''
    c['max_ulp']=c['max_ulp'] if c['finite_n'] else ''
    stats.append(c)
   pairs.extend(compar)
 directed=[]
 if cell and fn in CELL_DIRECTED_FUNCTIONS:
  # 新采集在 RA_COMPLETE 前追加 directed 硬门记录；旧采集没有这些记录，
  # 由 analyze 的调用方按空列表处理（判真值器会拒收无证据的 expf/logf cell 运行）。
  while True:
   try: line=next(it)
   except StopIteration: raise ValueError('目标输出被截断，缺少 RA_COMPLETE') from None
   parts=line.split()
   if parts and parts[0]=='RA_DIRECTED':
    directed.append(parse_directed(parts,fn));continue
   if not parts or parts[0]!='RA_COMPLETE':
    raise ValueError('目标输出在 RA_COMPLETE 前混入非 directed 记录: '+line[:120])
   complete=parts;break
 else:
  complete=get_record(it,'RA_COMPLETE')
 if len(complete)!=5 or complete[1]!=fn or complete[2:]!=[str(total_groups),str(total_values),'0']: raise ValueError('目标完成计数或失败数不符')
 try: extra=next(it)
 except StopIteration: extra=None
 if extra is not None: raise ValueError(f'完成标记后仍有记录: {extra[:120]}')
 if directed_rows is not None: directed_rows.extend(directed)
 return vlenb,total_groups,total_values


def read_csv(path):
 with Path(path).open(newline='',encoding='utf-8') as f: return list(csv.DictReader(f))


def environment_digest(fs,ids,commands,initial_budget=None):
 # 排除预期不同的数学 archive、由其生成的 ELF/bin 与 staging；其余身份及 NEMU 限额一致。
 kept=sorted((r['role'],r['sha256']) for r in ids if r['role'] not in ('archive','execution') and not r['role'].startswith(('elf-','binary-','staged-')))
 settings=[]
 for f in fs:
  rows=[r for r in commands if r['label']=='nemu-'+f]
  if len(rows)!=1: raise ValueError('NEMU 设置缺失或重复')
  argv=shlex.split(rows[0]['command'])
  if len(argv)!=4 or not re.fullmatch(r'[1-9]\d*',rows[0].get('timeout_seconds','')): raise ValueError('NEMU 超时记录缺失或非法')
  # 剩余限额会随已完成镜像的实际指令数变化；比较时要求初始总预算相同。
  budget=argv[2] if initial_budget is None else f'--max-instr={initial_budget}'
  settings.append((f,budget,rows[0]['timeout_seconds']))
 text='\n'.join('identity '+k+' '+v for k,v in kept)+'\n'+'\n'.join('nemu '+' '.join(s) for s in settings)
 return hashlib.sha256(text.encode('utf-8')).hexdigest()


def analyze(args):
 rd=args.run_dir.resolve();output=args.output_dir.resolve()
 if output.exists(): raise ValueError('output-dir 必须不存在')
 if not DATE.search(rd.name) or any('build' in p.lower() for p in rd.parts): raise ValueError('run-dir 名称或路径不符合运行目录约束')
 if rd not in output.parents: raise ValueError('分析输出必须放在相应独立运行目录下的新子目录')
 plan=read_csv(rd/'plan.csv')
 if len(plan)!=1 or plan[0]['role'] not in ('baseline','candidate') or plan[0]['build_only']!='0': raise ValueError('计划不存在、身份非法或仅构建尚未仿真')
 fs=selected(plan[0]['functions']);headers=Path(plan[0]['headers_dir'])
 cell=any(f in CELL_FUNCTIONS for f in fs) and bool(plan[0].get('lmuls',''));cell_lmuls=None
 samples=int(plan[0]['samples']) if plan[0]['samples'] else None
 nx_raw=plan[0].get('nx_only','0')
 if nx_raw not in ('0','1'): raise ValueError(f'计划 nx_only 必须为 0 或 1，得到 {nx_raw!r}')
 nx_only=nx_raw=='1'
 if nx_only and samples is None: raise ValueError('计划 --nx-only 缺少 --samples')
 if nx_only and any(f not in EXTRA_FUNCTIONS+CELL_FUNCTIONS for f in fs): raise ValueError('计划 --nx-only 只允许四函数、cosf/expf/logf')
 if any(f in EXTRA_FUNCTIONS for f in fs) and not nx_only: raise ValueError('计划四函数缺少 --nx-only')
 if cell:
  if len(fs)!=1 or not nx_only: raise ValueError('计划 f32 单格采集必须单独 --nx-only')
  raw=plan[0].get('lmuls','')
  if not raw: raise ValueError('计划缺少单格 LMUL 列表')
  cell_lmuls=parse_lmuls(raw)
 elif plan[0].get('lmuls'): raise ValueError('计划 LMUL 列表只用于 f32 单格采集（cosf/expf/logf）')
 remaining=int(plan[0]['max_instr'])
 if not 1<=remaining<=MAX_INSTR: raise ValueError('计划 NEMU 总预算非法')
 for f in fs: sample_count(f,samples)
 ids=read_csv(rd/'identities.csv');cmd=read_csv(rd/'commands.csv')
 roles=[r['role'] for r in ids]
 if len(roles)!=len(set(roles)): raise ValueError('身份记录重复')
 observer=[r for r in ids if r['role']=='observer']
 if len(observer)!=1 or not observer[0].get('snapshot'): raise ValueError('observer 身份/快照缺失或重复')
 observer_sha=observer[0]['sha256'];check_observer(observer_sha)
 if any(r['status']!='0' for r in cmd): raise ValueError('存在未成功命令')
 for f in fs:
  expected=(headers/FIXTURES[f][0]).resolve()
  matches=[r for r in ids if r['role']=='oracle-'+f]
  if len(matches)!=1 or Path(matches[0]['path'])!=expected or matches[0]['sha256']!=FIXTURES[f][3]: raise ValueError('运行 oracle 身份不符')
 if [r['label'] for r in cmd if r['label'].startswith('nemu-')]!=['nemu-'+f for f in fs]:
  raise ValueError('NEMU 命令顺序或函数覆盖不符')
 paths={};executions=[]
 for f in fs:
  paths[f],execution=clean_status(rd,f,ids,cmd,remaining)
  executions.append(execution);remaining-=execution['guest_instructions']
 exec_rows=read_csv(rd/'execution.csv')
 expected_exec=[dict((k,str(v)) for k,v in e.items()) for e in executions]
 if exec_rows!=expected_exec: raise ValueError('execution.csv 与 NEMU 统计不一致')
 exec_identity=[r for r in ids if r['role']=='execution']
 if len(exec_identity)!=1: raise ValueError('execution 采集身份缺失或重复')
 env_digest=environment_digest(fs,ids,cmd,initial_budget=int(plan[0]['max_instr']))
 snapshots={r['role']:identity_path(r,rd) for r in ids}
 for f in fs:
  for role in ('oracle-'+f,'semantic-'+f,'elf-'+f,'binary-'+f):
   row=next(r for r in ids if r['role']==role)
   if not row.get('snapshot'): raise ValueError(f'缺少快照: {role}')
 output.mkdir(parents=True);stats=[];paired=[];coverage=[];directed=[]
 # .partial suffix makes a killed or rejected analysis visibly incomplete.
 lanes=output/'lanes.csv.gz.partial';groups=output/'groups.csv.gz.partial'
 with gzip.open(lanes,'xt',newline='',encoding='ascii') as l, gzip.open(groups,'wt',newline='',encoding='ascii') as g:
  lw=csv.writer(l);lw.writerow(LANE_FIELDS);gw=csv.DictWriter(g,fieldnames=GROUP_FIELDS);gw.writeheader()
  for f in fs:
   expected_tls=checked_tls(rd,f,ids,cmd)
   vlenb,ncases,nvalues=analyze_function(f,paths[f],snapshots['oracle-'+f].parent,lw,gw,stats,paired,expected_tls,snapshots['semantic-'+f],samples,nx_only,
                     coverage_rows=coverage,lmuls=cell_lmuls,directed_rows=directed if cell else None)
   if not cell:
    coverage.append(dict(function=f,vlenb=vlenb,groups=ncases,emitted_lanes=nvalues,corpus_samples=sample_count(f,samples)))
 for row in ids: identity_path(row,rd)
 check_observer(observer_sha)
 for row in cmd:
  if row['label'].startswith(('nemu-','tls-final-')): check_streams(row)
 if cell and fs[0] in CELL_DIRECTED_FUNCTIONS:
  # directed 硬门必须有记录：空文件只可能来自旧版采集 ELF，必须暴露而不是静默放过。
  if not directed: raise ValueError(f'{fs[0]} 单格硬门没有 directed 记录（疑似旧版采集 ELF）')
  csv_write(output/'directed.csv',DIRECTED_FIELDS,[dict((field,row[field]) for field in DIRECTED_FIELDS) for row in directed])
 stat_fields=('function','interface','lmul','frm','n','finite_n','nonfinite_n','exact_bits','max_ulp','mean_ulp','sum_ulp','ulp0','ulp1','ulp2','ulp3','ulp4plus','historic_predicate_exceeded',
              'ref_pos_zero','ref_neg_zero','ref_pos_inf','ref_neg_inf','ref_nan','got_pos_zero','got_neg_zero','got_pos_inf','got_neg_inf','got_nan',
              'zero_ref_exact_bits','inf_ref_exact_bits','nan_ref_exact_bits','nan_ref_got_nan')
 csv_write(output/'summary.csv',stat_fields,stats)
 csv_write(output/'paired.csv',('function','interface','lmul','frm','paired_finite','closer_to_rne_reference','equal_distance','farther_from_rne_reference','nonfinite_unpaired'),paired)
 if cell:
  if not coverage: raise ValueError('f32 单格采集没有任何覆盖行')
  for row in coverage:
   if row['status']!='complete': raise ValueError(f"f32 单格采集覆盖不完整: {row['interface']}-m{row['lmul']}/{row['segment']}")
  csv_write(output/'coverage.csv',CELL_COVERAGE_FIELDS,coverage)
 else:
  csv_write(output/'coverage.csv',('function','vlenb','groups','emitted_lanes','corpus_samples'),coverage)
 csv_write(output/'execution.csv',EXEC_FIELDS,executions)
 execution_sha=sha(output/'execution.csv')
 lanes.rename(output/'lanes.csv.gz');groups.rename(output/'groups.csv.gz')
 archive=next(r for r in ids if r['role']=='archive')
 if cell:
  # The single-cell ledger carries the whole judgement input: which cells ran,
  # how many samples, and the measured instruction cost of the run.
  instr=sum(int(row['guest_instructions']) for row in executions)
  rows=[dict(role='run_role',value=plan[0]['role']),dict(role='archive_sha256',value=archive['sha256']),
        dict(role='functions',value=','.join(fs)),dict(role='interfaces',value='Nx'),
        dict(role='lmuls',value=','.join(str(lmul) for lmul in cell_lmuls)),
        dict(role='samples',value=str(samples)),
        dict(role='max_instr',value=str(int(plan[0]['max_instr']))),
        dict(role='guest_instructions',value=str(instr)),
        dict(role='exec_status',value='complete'),
        dict(role='environment_sha256',value=env_digest),dict(role='observer_sha256',value=observer_sha),
        dict(role='execution_sha256',value=execution_sha)]
  for role,name in (('lanes','lanes.csv.gz'),('groups','groups.csv.gz'),('summary','summary.csv'),('paired','paired.csv'),('coverage','coverage.csv')):
   rows.append(dict(role=role+'_sha256',value=sha(output/name)))
  if fs[0] in CELL_DIRECTED_FUNCTIONS: rows.append(dict(role='directed_sha256',value=sha(output/'directed.csv')))
 else:
  rows=[dict(role='run_role',value=plan[0]['role']),dict(role='archive_sha256',value=archive['sha256']),dict(role='functions',value=','.join(fs)),
        dict(role='environment_sha256',value=env_digest),dict(role='observer_sha256',value=observer_sha),
        dict(role='execution_sha256',value=execution_sha)]
  for role,name in (('lanes','lanes.csv.gz'),('groups','groups.csv.gz'),('summary','summary.csv'),('paired','paired.csv'),('coverage','coverage.csv')):
   rows.append(dict(role=role+'_sha256',value=sha(output/name)))
 check_observer(observer_sha)
 csv_write(output/'COMPLETE.csv',('role','value'),rows)
 print(f'{output}: 采集已核验；参考位型步距不是 MPFR 真值 ULP 判定')


def identity_map(directory):
 rows=read_csv(directory/'COMPLETE.csv'); out={r['role']:r['value'] for r in rows}
 files=(('lanes','lanes.csv.gz'),('groups','groups.csv.gz'),('summary','summary.csv'),('paired','paired.csv'),('coverage','coverage.csv'),('execution','execution.csv'))
 expected={'run_role','archive_sha256','functions','environment_sha256','observer_sha256','execution_sha256'} | {role+'_sha256' for role,_ in files}
 # Single-cell runs add the judged-cell ledger; the legacy shape stays exact.
 cell_extra={'interfaces','lmuls','samples','max_instr','guest_instructions','exec_status'}
 if 'lmuls' in out: expected=expected | cell_extra
 # expf/logf 单格运行额外绑定 directed 硬门表格。
 if 'directed_sha256' in out:
  expected=expected | {'directed_sha256'}
  if sha(directory/'directed.csv')!=out['directed_sha256']: raise ValueError('分析数据身份变化: directed.csv')
 if len(out)!=len(rows) or set(out)!=expected: raise ValueError('分析完成清单不完整')
 for role,name in files:
  if sha(directory/name)!=out[role+'_sha256']: raise ValueError('分析数据身份变化: '+name)
 return out


def compare(args):
 first=args.baseline.resolve();second=args.candidate.resolve();out=args.output.resolve()
 if out.exists(): raise ValueError('比较输出不得覆盖')
 for directory in (first,second):
  roles={row['role']:row['value'] for row in read_csv(directory/'COMPLETE.csv')}
 if first==second: raise ValueError('baseline 和 candidate 必须为独立运行结果')
 a=identity_map(first);b=identity_map(second)
 if a['run_role']!='baseline' or b['run_role']!='candidate' or a['functions']!=b['functions']: raise ValueError('baseline/candidate 角色或函数集不匹配')
 if a['archive_sha256']==b['archive_sha256']: raise ValueError('baseline/candidate 的数学库完全相同；请先核对身份')
 if a['environment_sha256']!=b['environment_sha256'] or a['observer_sha256']!=b['observer_sha256']: raise ValueError('编译器、其他库、采样源码、oracle 或模拟器配置不同；拒绝比较')
 observer_sha=a['observer_sha256'];check_observer(observer_sha)
 if read_csv(first/'coverage.csv')!=read_csv(second/'coverage.csv'):
  raise ValueError('两次分析的实际 VLEN 或覆盖计数不同，拒绝比较')
 for d in (first,second):
  if not any(DATE.search(p.name) and all('build' not in x.lower() for x in p.parts) for p in [d,*d.parents]): raise ValueError('输入不属于带日期的运行目录')
 if first not in out.parents: raise ValueError('比较输出必须位于 baseline 已核验分析目录内')
 rows={}
 with gzip.open(first/'lanes.csv.gz','rt',newline='',encoding='ascii') as f1,gzip.open(second/'lanes.csv.gz','rt',newline='',encoding='ascii') as f2:
  r1=csv.DictReader(f1);r2=csv.DictReader(f2)
  if tuple(r1.fieldnames or ())!=LANE_FIELDS or tuple(r2.fieldnames or ())!=LANE_FIELDS: raise ValueError('lane CSV 标题不符')
  for x,y in itertools.zip_longest(r1,r2):
   if x is None or y is None: raise ValueError('两运行样本数不等')
   if any(x[k]!=y[k] for k in LANE_FIELDS if k not in ('y_bits','rne_ref_ulp')): raise ValueError('两运行的模式、调用样本、输入或参考位不一致')
   key=tuple(x[k] for k in ('function','interface','lmul','frm'))
   row=rows.setdefault(key,dict(zip(('function','interface','lmul','frm'),key),n=0,bit_difference=0,closer=0,equal_distance=0,farther=0,nonfinite_or_semantic=0))
   row['n']+=1;row['bit_difference']+=int(x['y_bits']!=y['y_bits'])
   if not x['ref_bits']: row['nonfinite_or_semantic']+=1;continue
   width=4*len(x['ref_bits']);ref=int(x['ref_bits'],16);da=distance(int(x['y_bits'],16),ref,width);db=distance(int(y['y_bits'],16),ref,width)
   if da is None or db is None: row['nonfinite_or_semantic']+=1
   else: row['closer']+=int(db<da);row['equal_distance']+=int(db==da);row['farther']+=int(db>da)
 check_observer(observer_sha)
 csv_write(out,('function','interface','lmul','frm','n','bit_difference','closer','equal_distance','farther','nonfinite_or_semantic'),rows.values())
 print(f'{out}: 比较的是相同输入与同一 RNE 舍入参考的距离，不是数学误差优劣')


def main(argv=None):
 p=argparse.ArgumentParser(description=__doc__);sub=p.add_subparsers(dest='action',required=True)
 r=sub.add_parser('run',help='仅构建，或显式提供 NEMU 运行；每函数一个镜像')
 for arg in ('gcc','archive','scalar-libm','headers-dir','build-dir','run-dir'): r.add_argument('--'+arg,type=Path,required=True)
 r.add_argument('--role',choices=('baseline','candidate'),required=True);r.add_argument('--functions',default=','.join(FUNCTIONS))
 r.add_argument('--build-only',action='store_true');r.add_argument('--nemu',type=Path);r.add_argument('--max-instr',type=int);r.add_argument('--timeout',type=int)
 r.add_argument('--samples',type=int,help='每函数确定性抽取 N 条冻结输入，只采 RNE（省略则全量五模式）')
 r.add_argument('--nx-only',action='store_true',help='四函数 atan/atan2/acos/log10 的真实 Nx m1/m2 限额 RNE，或 cosf/expf/logf 的 Nx 单格采集；必须与 --samples 同用')
 r.add_argument('--lmuls',default=None,help='f32 单格采集的 LMUL 子集，如 1 或 1,2,4,8（只用于 --nx-only --samples cosf/expf/logf）')
 a=sub.add_parser('analyze',help='核验 NEMU、样本和状态并生成逐 lane CSV、分布及配对统计')
 a.add_argument('--run-dir',type=Path,required=True);a.add_argument('--output-dir',type=Path,required=True)
 c=sub.add_parser('compare',help='基于两个已核验运行按相同样本比较')
 c.add_argument('--baseline',type=Path,required=True);c.add_argument('--candidate',type=Path,required=True);c.add_argument('--output',type=Path,required=True)
 args=p.parse_args(argv)
 try:
  {'run':run,'analyze':analyze,'compare':compare}[args.action](args)
 except (OSError,ValueError,KeyError,RuntimeError,subprocess.SubprocessError) as exc:
  p.exit(2,f'精度观察停止：{exc}\n')
 return 0


if __name__=='__main__': sys.exit(main())
