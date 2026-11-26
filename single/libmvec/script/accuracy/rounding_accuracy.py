#!/usr/bin/env python3
"""直接入口输出采集：七函数全量五 frm 观察/限额 RNE，四函数 Nx 限额 RNE，
sinf Phase1 五 frm Nx m1 采集（语料与身份来自冻结 p1 manifest）。

sinf 模式与其它函数分开：语料顺序、sample_id、期望 lane 数由冻结 manifest
决定；输出 lanes.csv.gz / coverage.csv / states.csv / COMPLETE.csv 直接满足
script/accuracy/mpfr_accuracy.py --sinf-gate 的消费契约（judge 仍独立现算
MPFR 真值，不读 collector 的 ref，空 ref 不写零）。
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
FUNCTIONS = ('log', 'exp', 'expf', 'logf', 'pow', 'sin', 'cos')
# Migrated four-function path: Nx m1/m2 only, fixed 1024-sample MPFR oracle
# headers pinned with the same b013a71 SHA256 values as mpfr_accuracy.py.
EXTRA_FUNCTIONS = ('atan', 'atan2', 'acos', 'log10')
# sinf Phase1 pilot: five frm x Nx m1 over the frozen manifest, no array
# entry, no frozen numeric reference (the strict judge computes truth itself).
SINF = 'sinf'
# Opt-in f32 VLA Nx cells (cosf).  FUNCTIONS keeps the default seven-function
# behaviour: cosf runs only when explicitly selected with --functions cosf.
# The installed archive exports only `_ZGV{m}Nxv_cosf` (variable Nx, unmasked),
# so a cell is (interface=Nx, LMUL in --lmuls, mask=unmasked) and masked or
# fixed-N cosf cells are rejected instead of being silently skipped.
CELL_FUNCTIONS = ('cosf',)
CELL_LMULS = (1, 2, 4, 8)
CELL_SEMANTICS = 'cosf-semantics.h'
# Fixed semantic probe grid for cell runs: one input broadcast across every
# lane (so a call's aggregated fflags belong to that input) x the four
# entering-VL states.
CELL_SEMANTIC_MIXED = 1
CELL_SEMANTIC_IVS = 4
CELL_COUNT_MACRO = {'cosf': 'COSF_ACCURACY_COUNT'}
CELL_COVERAGE_FIELDS = ('function', 'interface', 'lmul', 'mask', 'segment',
                        'expected_calls', 'observed_calls', 'expected_lanes',
                        'observed_lanes', 'status')
ALL_FUNCTIONS = FUNCTIONS + EXTRA_FUNCTIONS + (SINF,) + CELL_FUNCTIONS
BINARY_FUNCTIONS = ('pow', 'atan2')
SINF_MANIFEST_FIELDS = ('sample_id', 'function', 'interface', 'lmul', 'x_bits',
                        'status', 'expected_kind')
SINF_PLAN_FILES = ('README.md', 'p1-run-params.csv', 'p1-samples.csv')
# G2 cell collection: 16 cells = {variable Nx, fixed N} x LMUL 1/2/4/8 x
# {unmasked, masked}. Cells are identified as <interface>-m<lmul>-<mask>;
# interface uses the matrix names (variable/fixed), lanes.csv keeps the
# historical Nx/array spelling so the old fixtures stay readable.
SINF_INTERFACES = {'variable': 0, 'fixed': 1}
SINF_IFACE_TEXT = ('Nx', 'array')
SINF_MASKS = ('unmasked', 'masked')
# Pass kinds emitted by the target driver for one cell.
#   0 = unmasked (numeric + semantic)
#   1 = masked all_active (numeric gate lanes + semantic)
#   2 = masked alternating (active-lane cross-check rows, no gate lanes)
#   3 = masked all_zero (inactive-only sNaN probes, no lane rows)
SINF_PASS_NAMES = {0: 'unmasked', 1: 'all_active', 2: 'alternating', 3: 'all_zero'}
SINF_PASS_KINDS = {'unmasked': (0,), 'masked': (1, 2, 3)}
# Signaling NaN placed in inactive lanes of masked captures: it must never be
# processed, so any invalid flag observed on an all-zero capture is evidence.
SINF_INACTIVE_DANGER = 0x7f800001
SINF_COVERAGE_FIELDS = ('function', 'interface', 'lmul', 'mask', 'segment',
                        'expected_calls', 'observed_calls', 'expected_lanes',
                        'observed_lanes', 'pilot_plan_sha256', 'status')
SINF_STATE_FIELDS = ('cell', 'mask_mode', 'state_id', 'frm', 'seed_flags', 'calls',
                     'flags_union', 'errno_nonzero', 'frm_after_mismatch', 'status')
# Default corpus declaration (the frozen Phase1 pilot bundle). A plan dir may
# override it in p1-run-params.csv with corpus_* columns; the frozen header is
# then pinned by the declared SHA instead of FIXTURES['sinf'].
SINF_CORPUS_DEFAULT = dict(header='sinf-phase1.h', array='sinf_phase1_input',
                           count=156,
                           sha256='3df1ded32ec855f977c053f38e8f4de4984b306a72f975420bb8659d15b37702',
                           count_macro='SINF_PHASE1_COUNT', corpus_id='sinf-phase1',
                           segments='finite_hot;finite_cold;special')
SINF_CORPUS = dict(SINF_CORPUS_DEFAULT)
# Only the platform-independent ±0 sign probes exist for sinf: the 28 semantic
# samples are part of the manifest corpus, not a separate frozen table.
SINF_SEMANTICS = ((0x00000000, 0x00000000), (0x80000000, 0x00000000))
FIXTURES = {
 'exp': ('exp-unit.h',102039,1,'86b1414a952b04f5e30f62ba78e441dfc11b51f83a3fa65889c84e354cf64274'),
 'expf': ('expf-unit.h',100608,2,'d70e24909b2b1d2203e5d382b9643a427f90cc58f2747232b0fc81b334538106'),
 'logf': ('logf-unit.h',101385,3,'f5f37d8873c667f8e3a0c8c3576c1c93535695b04069ee352d6f16fbbe7ce1d1'),
 'log': ('log-unit.h',104965,1,'e07f8f882e82a1000fe2e785199bf0ebba2872e1f6a900decb0ccd2217b5e208'),
 'sin': ('trigvec-unit-data.h',103084,1,'247d2680e11043be5dd3c7a77639c948071362a68f44980fb8e38d148d1bae6d'),
 'cos': ('trigvec-unit-data.h',103084,1,'247d2680e11043be5dd3c7a77639c948071362a68f44980fb8e38d148d1bae6d'),
 'pow': ('powvec_unit_data.h',124238,1,'a4dbbb9daea603282f8f4df2734cf18e1075fc5adaff02c2a4fb7e5ff187898e'),
 # limit=0: the historic value predicate is not defined for these; the MPFR
 # RNE truth gate consumes the lanes instead.
 'atan': ('atan.h',1024,0,'8a04a576598909c1212e54395e285f770477d13af41d055a17fd47188945469f'),
 'atan2': ('atan2.h',1024,0,'3f49c37d21c34814ff107d5440897a474975008da84c006db4ba01ad8298eb00'),
 'acos': ('acos.h',1024,0,'8db89b881800aa8de5c6ed36382cd0247aee1fc7d1eb3ea78ced9057e6222b28'),
 'log10': ('log10.h',1024,0,'65edb80043ef74474bdb5bac3ab1f8cda4d1e1be0fbf0ca2bebbf0d2941523a6'),
 # Frozen Phase1 corpus header: 156 required samples in manifest order
 # (128 finite + 28 special); the 16 benign_fill rows are never emitted.
 # Provenance: p1-samples.csv SHA256 1b4c5ebb4c7f2d028c2925d5117470cacbcbcfad67eb36d0595a1e43d937b307.
 'sinf': ('sinf-phase1.h',156,0,'3df1ded32ec855f977c053f38e8f4de4984b306a72f975420bb8659d15b37702'),
 # Frozen cosf accuracy corpus (materialize_precision_corpus.py output, copied
 # into tests/accuracy/oracles and shipped beside its manifest and SHA256SUMS).
 # limit=0: the historic encoding-step predicate is not defined here; the MPFR
 # RNE truth gate consumes the lanes instead.
 'cosf': ('cosf-accuracy-corpus.h',8192,0,'b45403b56fe43888ce42de3b88fe63a5345b5b709d407fd1817b2c8d45ba1376')}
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
# sinf cell runs append the mask identity per lane row; other functions keep the
# historical 10-column ledger so their fixtures and compare path are untouched.
SINF_LANE_FIELDS = LANE_FIELDS + ('mask', 'mask_mode', 'lane_active')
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
 if fn in CELL_FUNCTIONS: return ('input_bits',None,'reference_bits')
 if fn==SINF: return (SINF_CORPUS['array'],None,None)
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
 width=32 if fn in ('logf','expf',SINF)+CELL_FUNCTIONS else 64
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
 if fn==SINF:
  # Identity of this table is the frozen manifest bundle, not a separate header;
  # callers pass headers/FIXTURES['sinf'][0] as the identity file.
  return (Path(source) if source is not None else None),list(SINF_SEMANTICS)
 if fn in CELL_FUNCTIONS:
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
 if fn==SINF:
  if samples is not None: raise ValueError('sinf 固定采集冻结 manifest 全量五 frm，不接受 --samples')
  return total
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
 if fn in CELL_FUNCTIONS:
  path=Path(headers)/CELL_SEMANTICS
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


def cell_case_lines(path,pairs,lmuls,samples,count_macro=CELL_COUNT_MACRO['cosf']):
 sym=('_ZGV1Nxv_cosf','_ZGV2Nxv_cosf','_ZGV4Nxv_cosf','_ZGV8Nxv_cosf')
 lines=[f'#include "{path.resolve()}"','#define FN_TEXT "cosf"','#define SINGLE 1','#define BINARY 0',
        '#define KIND 0','#define NX_ONLY 1','#define CANONICAL_VL 1',
        f'#define LMUL_BITS {lmuls_mask(lmuls)}u',
        f'#define SEMANTIC_MIXED {CELL_SEMANTIC_MIXED}',f'#define SEMANTIC_IVS {CELL_SEMANTIC_IVS}',
        f'#define ORACLE_COUNT {count_macro}','#define ORACLE_LIMIT 0',
        '#define ORACLE_X input_bits','#define ORACLE_REF reference_bits']
 for i,name in enumerate(sym): lines.append(f'#define NX{i+1} {name}')
 if samples is not None: lines.append(f'#define SAMPLE_COUNT {samples}')
 lines.append('static const uint32_t semantic[][2]={'+','.join('{0x%xU,0x%xU}'%pair for pair in pairs)+'};')
 return lines


def case_header(dest,headers,fn,samples=None,nx_only=False,cells=None,semantic_mixed=2,semantic_ivs=4,case_mask_samples=16,lmuls=None):
 path=Path(headers)/FIXTURES[fn][0]
 if fn==SINF:
  if not cells: raise ValueError('sinf 采集缺少格列表')
  if int(semantic_mixed) not in (0,1,2) or int(semantic_ivs) not in (1,2,4): raise ValueError('sinf 语义探针档位非法')
  if not 1<=int(case_mask_samples)<=1024: raise ValueError('sinf 掩码段样本上限非法')
 _,pairs=semantics(fn,semantic_source(headers,fn))
 if fn==SINF:
  if any(c in str(path.resolve()) for c in ('"','\n','\\')): raise ValueError('oracle 路径不能安全写入 C 头')
  lines=sinf_case_lines(path,pairs,cells,semantic_mixed,semantic_ivs,case_mask_samples)
  Path(dest).write_text('\n'.join(lines)+'\n',encoding='ascii')
  return
 if fn in CELL_FUNCTIONS:
  if not nx_only: raise ValueError(f'{fn} 采集必须 --nx-only：该库只有 Nx 入口')
  if not lmuls: raise ValueError(f'{fn} 采集缺少 LMUL 列表')
  if samples is None: raise ValueError(f'{fn} 采集需要 --samples 限额 RNE')
  if any(c in str(path.resolve()) for c in ('"','\n','\\')): raise ValueError('oracle 路径不能安全写入 C 头')
  _,pairs=semantics(fn,semantic_source(headers,fn))
  lines=cell_case_lines(path,pairs,lmuls,sample_count(fn,samples))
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


def pilot_plan_dir(path):
 d=Path(path).resolve()
 missing=[name for name in SINF_PLAN_FILES if not (d/name).is_file()]
 if missing: raise ValueError('sinf manifest 目录缺少: '+','.join(missing))
 return d


def pilot_plan_digest(directory):
 # Identical rule to mpfr_accuracy.py --sinf-gate: sorted name,sha256 lines.
 text=''.join(f'{name},{sha(Path(directory)/name)}\n' for name in sorted(SINF_PLAN_FILES))
 return hashlib.sha256(text.encode('ascii')).hexdigest()


def pilot_plan_params(directory):
 # Optional corpus declaration columns live in the frozen p1-run-params.csv row;
 # the pilot_plan digest rule (three files) is unchanged, so old bundles keep
 # byte-identical digests and the frozen COMPLETE fixtures stay valid.
 path=Path(directory)/'p1-run-params.csv'
 with path.open(newline='',encoding='utf-8') as stream:
  rows=list(csv.DictReader(stream))
 return rows[0] if rows else {}


def sinf_corpus_spec(directory):
 spec=dict(SINF_CORPUS_DEFAULT)
 for col,key in (('corpus_header','header'),('corpus_array','array'),('corpus_count','count'),
                 ('corpus_sha256','sha256'),('corpus_count_macro','count_macro'),
                 ('corpus_id','corpus_id'),('corpus_segments','segments')):
  value=(pilot_plan_params(directory).get(col) or '').strip()
  if value: spec[key]=value
 try: spec['count']=int(spec['count'])
 except (TypeError,ValueError): raise ValueError('sinf 语料声明 corpus_count 非法') from None
 if not re.fullmatch(r'[0-9a-f]{64}',spec['sha256']):
  raise ValueError('sinf 语料声明 corpus_sha256 非法')
 if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*',spec['array']) or not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*',spec['count_macro']):
  raise ValueError('sinf 语料声明 corpus_array/corpus_count_macro 非法')
 return spec


def apply_sinf_corpus(spec):
 # The declared frozen header replaces the hard-coded Phase1 pin for this run.
 SINF_CORPUS.clear();SINF_CORPUS.update(spec)
 FIXTURES[SINF]=(spec['header'],spec['count'],0,spec['sha256'])
 return spec


SINF_NX_SYMBOLS=('_ZGV1Nxv_sinf','_ZGV2Nxv_sinf','_ZGV4Nxv_sinf','_ZGV8Nxv_sinf')
SINF_NM_SYMBOLS=('_ZGV1Mxv_sinf','_ZGV2Mxv_sinf','_ZGV4Mxv_sinf','_ZGV8Mxv_sinf')
SINF_FX_SYMBOLS=('_ZGV1N4v_sinf','_ZGV2N8v_sinf','_ZGV4N16v_sinf','_ZGV8N32v_sinf')
SINF_FM_SYMBOLS=('_ZGV1M4v_sinf','_ZGV2M8v_sinf','_ZGV4M16v_sinf','_ZGV8M32v_sinf')


def cell_label(iface,lmul,mask):
 return f'{("variable","fixed")[iface]}-m{lmul}-{mask}'


def parse_sinf_cells(text):
 # Accept the matrix spelling variable-m2-masked / fixed-m8-unmasked and the
 # short Nx-1-unmasked alias; returns tuples (iface, lmul, mask).
 if not text: raise ValueError('sinf 格列表为空')
 cells=[]
 for raw in text.split(','):
  token=raw.strip()
  if not token: raise ValueError('sinf 格列表含空项')
  m=re.fullmatch(r'([A-Za-z]+)[-/]m?([0-9]+)[-/](unmasked|masked)',token)
  if not m: raise ValueError(f'sinf 格非法: {token}')
  iface={'variable':0,'Nx':0,'Nx':0,'fixed':1,'array':1}.get(m[1])
  if iface is None: raise ValueError(f'sinf 格接口非法: {token}')
  lmul=int(m[2])
  if lmul not in (1,2,4,8): raise ValueError(f'sinf 格 LMUL 非法: {token}')
  cell=(iface,lmul,m[3])
  if cell in cells: raise ValueError(f'sinf 格重复: {token}')
  cells.append(cell)
 return cells


# The target prints the real LMUL (1<<index) in every group record, so cell
# bookkeeping and the analyzer share one identity without a mapping table.
SINF_LMUL_INDEX={1:0,2:1,4:2,8:3}


def sinf_cell_bits(cells):
 # Driver pass bit index: ((iface*4)+lmul_index)*4 + pass kind, with the
 # driver's 0..3 LMUL lane index (LMUL 1/2/4/8 -> 0/1/2/3).
 bits=0
 for iface,lmul,mask in cells:
  for kind in SINF_PASS_KINDS[mask]:
   bits|=1<<(((iface*4)+SINF_LMUL_INDEX[lmul])*4+kind)
 return bits


def sinf_case_lines(path,pairs,cells,semantic_mixed,semantic_ivs,mask_samples=16):
 if not cells: raise ValueError('sinf 格列表为空')
 lines=[f'#include "{path.resolve()}"','#define FN_TEXT "sinf"','#define SINGLE 1','#define BINARY 0',
        '#define KIND 1','#define NX_ONLY 0','#define CANONICAL_VL 1','#define LMULS 4',
        '#define SINF_CELLS 1',f'#define CELL_BITS {sinf_cell_bits(cells)}u',
        f'#define SEMANTIC_MIXED {int(semantic_mixed)}',f'#define SEMANTIC_IVS {int(semantic_ivs)}',
        f'#define MASK_SAMPLES {int(mask_samples)}',
        f"#define ORACLE_COUNT {SINF_CORPUS['count_macro']}",'#define ORACLE_LIMIT 0',
        f"#define ORACLE_X {SINF_CORPUS['array']}",'#define ORACLE_REF 0']
 for index,(name,symbols) in enumerate((('NX',SINF_NX_SYMBOLS),('NM',SINF_NM_SYMBOLS),
                                       ('FX',SINF_FX_SYMBOLS),('FM',SINF_FM_SYMBOLS))):
  for i,symbol in enumerate(symbols): lines.append(f'#define {name}{i+1} {symbol}')
 lines.append('static const uint32_t semantic[][2]={'+','.join('{0x%xU,0x%xU}'%p for p in pairs)+'};')
 return lines


def sinf_cell_groups(iface,lmul,full,corpus,sem,kmode,semantic_mixed=2,semantic_ivs=4,mask_samples=16):
 # Mirror of the target cell_pass() order: one frm block is the numeric/mask
 # loop followed (for kmode<=1) by the +/-0 semantic probes. `full` is the
 # lane count of one call: LMUL*vlenb/4 for variable cells, the architectural
 # 4*LMUL for fixed cells. Yields (kind,id,n,emit,incoming,values,active).
 xs,zs,_=corpus;count=len(xs);width=4
 # Mask-only passes run over at most mask_samples corpus samples (identity when
 # the corpus is smaller); numeric/all-active passes always cover the corpus.
 limit=count
 if kmode>1 and mask_samples<count: limit=mask_samples
 p=0
 while p<limit:
  # Mirror of the target: variable cells call with the remaining active lanes,
  # fixed cells always call the full 4*LMUL width (padding stays inactive).
  width_lanes=full
  emit=width_lanes if width_lanes<count-p else count-p
  n=emit if iface==0 else width_lanes
  values=[];active=[]
  for i in range(n):
   j=p+i if p+i<count else count-1
   on=(kmode==0) or (kmode==1 and i<emit) or (kmode==2 and i<emit and i%2==0)
   if kmode==3 or not on:
    values.append((SINF_INACTIVE_DANGER,0));active.append(0)
   else:
    values.append((xs[j],0));active.append(1 if on else 0)
  # The call width is exactly n active lanes (variable cells entered with the
  # remaining lane count, fixed cells with the architectural 4*LMUL width).
  incoming=0 if iface else n
  yield ('C' if kmode<=1 else 'M',p,n,emit,incoming,values,active)
  p+=emit
 if kmode>1: return
 ns=len(sem)
 for mix in range(semantic_mixed):
  for sindex in range(ns):
   for iv in range(semantic_ivs):
    values=[(sem[(sindex+i)%ns] if mix else sem[sindex]) for i in range(full)]
    incoming=0 if iface else (0,1,full-1,full)[iv]
    yield ('S',((mix*ns+sindex)*semantic_ivs+iv),full,full,incoming,
           [(x,0) for x,_ in values],[1]*full)


def sinf_kind(bits):
 exponent=(bits>>23)&0xff; mantissa=bits&0x7fffff
 if exponent==0: return 'zero' if mantissa==0 else 'subnormal'
 if exponent==0xff: return 'nan' if mantissa else 'inf'
 return 'normal'


def load_sinf_manifest(directory,segments=None):
 # 7-column minimum contract; benign_fill is registered but never emitted.
 # interface/lmul may be declared as `any` for the G2 corpus bundle: one frozen
 # corpus feeds all 16 cells, so the manifest identifies the corpus, while the
 # judged cell is carried by the lane rows / --cell filter instead.
 path=Path(directory)/'p1-samples.csv'
 with path.open(newline='',encoding='utf-8') as stream:
  reader=csv.DictReader(stream); rows=list(reader); header=tuple(reader.fieldnames or ())
 missing=[name for name in SINF_MANIFEST_FIELDS if name not in header]
 if missing: raise ValueError('sinf manifest 缺列: '+','.join(missing))
 if not rows: raise ValueError('sinf manifest 为空')
 pilot_classes=('finite_hot','finite_cold','special')
 declared=set()
 if segments:
  declared={name for name in segments if name}
 seen=set();required=[];benign=[];pilot=False
 for row in rows:
  sample=row['sample_id']
  if not sample or sample in seen: raise ValueError('sinf manifest sample_id 为空或重复')
  seen.add(sample)
  if row['function']!='sinf' or row['interface'] not in ('Nx','any') or row['lmul'] not in ('1','any'):
   raise ValueError(f'sinf manifest {sample}: 必须是 sinf/Nx/1（多格语料可声明 any）')
  try: bits=int(row['x_bits'],16)
  except ValueError: raise ValueError(f'sinf manifest {sample}: x_bits 非法') from None
  if not 0<=bits<=0xffffffff: raise ValueError(f'sinf manifest {sample}: x_bits 越界')
  expected=row['expected_kind']; actual=sinf_kind(bits)
  if expected not in ('finite','zero','subnormal','inf','nan'): raise ValueError(f'sinf manifest {sample}: expected_kind 非法')
  if expected=='finite' and actual!='normal': raise ValueError(f'sinf manifest {sample}: 声明 finite 实际 {actual}')
  if expected in ('zero','subnormal','inf') and actual!=expected: raise ValueError(f'sinf manifest {sample}: 声明 {expected} 实际 {actual}')
  if expected=='nan' and actual!='nan': raise ValueError(f'sinf manifest {sample}: 声明 nan 实际 {actual}')
  if row['status']!='required': raise ValueError(f'sinf manifest {sample}: Phase1 只收 required 行')
  class_=row.get('class','')
  if class_=='benign_fill': benign.append(sample)
  elif class_=='' or class_ in pilot_classes or class_ in declared:
   if class_ in pilot_classes: pilot=True
   required.append(dict(sample_id=sample,x_bits=bits,expected_kind=expected,class_=class_))
  else: raise ValueError(f'sinf manifest {sample}: class 非法 {class_}')
 if pilot:
  # Phase1 pilot bundle keeps its frozen 128+28+16 quota; a corpus bundle that
  # declares its own segments is validated against the declaration instead.
  finite=sum(1 for row in required if row['class_'] in ('finite_hot','finite_cold'))
  special=sum(1 for row in required if row['class_']=='special')
  if (finite,special,len(benign))!=(128,28,16):
   raise ValueError(f'sinf manifest 配额不符: finite={finite} special={special} benign={len(benign)}')
 return required


def check_sinf_header(headers,manifest):
 # The frozen header must equal the manifest order: the judge rejects any lane
 # whose x_bits differs from the manifest, so a drifted header would only fail
 # after the whole target run.
 values=list(oracle(Path(headers),SINF)[0])
 if values!=[row['x_bits'] for row in manifest]:
  raise ValueError('冻结 sinf-phase1.h 的输入序列与 p1 manifest 不一致')


def sinf_state_rows(groups):
 # Per (cell, mask mode, frm) state aggregate from real RA_GROUP observations;
 # flags are the post-call sticky bits, errno the observed value (the driver
 # zeroes both first). Masked all-zero captures keep sNaN inputs inactive, so a
 # non-zero flags_union there is exception-leak evidence, not a numeric result.
 buckets={}
 for row in groups:
  key=(row['interface'],row['lmul'],SINF_PASS_NAMES[row['mask_mode']],row['frm'])
  bucket=buckets.setdefault(key,dict(cell=f"{row['interface']}-m{row['lmul']}-{SINF_PASS_NAMES[row['mask_mode']]}",
                                     mask_mode=SINF_PASS_NAMES[row['mask_mode']],state_id='flags0',frm=row['frm'],seed_flags='0',
                                     calls=0,flags_union=0,errno_nonzero=0,frm_after_mismatch=0,status='complete'))
  bucket['calls']+=1;bucket['flags_union']|=int(row['flags'])
  bucket['errno_nonzero']+=int(int(row['errno'] or 0)!=0)
  bucket['frm_after_mismatch']+=int(row['frm_after']!=row['frm'])
 return [buckets[key] for key in sorted(buckets)]


def sinf_identity_digest(ids,plan_sha):
 kept=sorted((row['role'],row['sha256']) for row in ids)
 text='\n'.join(f'{role} {value}' for role,value in kept)+f'\npilot_plan_sha256 {plan_sha}\n'
 return hashlib.sha256(text.encode('utf-8')).hexdigest()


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
 sinf=fs==[SINF]
 if SINF in fs and len(fs)!=1: raise ValueError('sinf 必须单独采集：--functions sinf')
 if sinf and args.sinf_plan_dir is None: raise ValueError('sinf 采集需要 --sinf-plan-dir 指向冻结 p1 manifest 目录')
 if sinf and args.nx_only: raise ValueError('sinf 模式隐含 Nx m1，不需要 --nx-only')
 if not sinf and args.sinf_plan_dir is not None: raise ValueError('--sinf-plan-dir 只用于 --functions sinf')
 cells=parse_sinf_cells(args.sinf_cells) if sinf else None
 cell_fs=[f for f in fs if f in CELL_FUNCTIONS]; lmuls=None
 if cell_fs:
  if len(fs)!=1: raise ValueError('cosf 必须单独采集：--functions cosf')
  if not args.nx_only: raise ValueError('cosf 采集需要 --nx-only（该库只有 Nx 入口）')
  if samples is None: raise ValueError('cosf 采集需要 --samples 限额 RNE')
  lmuls=parse_lmuls(args.lmuls)
 elif args.lmuls is not None: raise ValueError('--lmuls 只用于 f32 单格采集（cosf）')
 spec=apply_sinf_corpus(sinf_corpus_spec(pilot_plan_dir(args.sinf_plan_dir))) if sinf else None
 manifest=load_sinf_manifest(pilot_plan_dir(args.sinf_plan_dir),segments=spec['segments'].split(';')) if sinf else None
 if args.nx_only and samples is None: raise ValueError('--nx-only 只用于 --samples 限额 RNE 采集')
 if extras and not args.nx_only: raise ValueError('四函数必须显式 --nx-only 且只采 Nx m1/m2')
 if args.nx_only and any(f not in EXTRA_FUNCTIONS+CELL_FUNCTIONS for f in fs):
  raise ValueError('--nx-only 当前只接 atan/atan2/acos/log10 和 cosf')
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
 if sinf: check_sinf_header(headers,manifest)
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
 if sinf:
  plan_fields=plan_fields+('sinf_plan_dir','pilot_plan_sha256','sinf_cells','sinf_semantic_mixed','sinf_semantic_ivs','sinf_mask_samples','corpus_id')
  plan_row.update(sinf_plan_dir=str(pilot_plan_dir(args.sinf_plan_dir)),
                  pilot_plan_sha256=pilot_plan_digest(args.sinf_plan_dir),
                  sinf_cells=','.join(cell_label(*cell) for cell in cells),
                  sinf_semantic_mixed=int(args.sinf_semantic_mixed),sinf_semantic_ivs=int(args.sinf_semantic_ivs),
                  sinf_mask_samples=int(args.sinf_mask_samples),
                  corpus_id=spec['corpus_id'])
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
  case_header(d/'rounding_case.h',headers,f,samples,nx_only=args.nx_only,cells=cells,
              semantic_mixed=args.sinf_semantic_mixed,semantic_ivs=args.sinf_semantic_ivs,
              case_mask_samples=args.sinf_mask_samples,lmuls=lmuls)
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


def expected_groups(fn,iface,m,vlenb,corpus,sem,oracle_count=None,semantic_mixed=2,semantic_ivs=4):
 xs,zs,_=corpus; count=len(xs); width=4 if fn in ('logf','expf',SINF)+CELL_FUNCTIONS else 8
 if fn==SINF:
  # sinf cells are strictly the 16-cell generator; the legacy single-shape
  # caller gets the unmasked variable cell with the historical semantic grid.
  yield from sinf_cell_groups(iface,m,m*vlenb//width if iface==0 else 4*m,corpus,sem,0,
                              semantic_mixed,semantic_ivs)
  return
 full=m*vlenb//width; p=li=0
 total=count if oracle_count is None else oracle_count
 split=(115422*count+total-1)//total if fn=='pow' else 0
 while p<count:
  if iface==0: n=full
  elif fn in ('sin','cos') or fn==SINF: n=min(257,count-p)
  elif fn=='pow':
   n=min(257,count-p)
   if p<split<p+n: n=split-p
  else: n=min(LENGTHS[li%len(LENGTHS)],count-p)
  emit=min(n,count-p)
  # sinf Phase1 emits canonical full-VL lanes only: manifest samples must be
  # judged on active lanes, so the four incoming-vl states are not cycled.
  # Cell collection enters with the full VL so every emitted lane is active;
  # the legacy path keeps the historical rotating entering-vl states.
  incoming=0 if iface else (full if (fn==SINF or fn in CELL_FUNCTIONS) else (0,1,full-1,full)[li%4])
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
 # 14-field record, shared with the sinf cell path:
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


SINF_STATE_SEGMENT='semantic'


def parse_sinf_group(parts,iface,lmul,rm,kmode,spec):
 # 14-field cell record: iface m rm mask_mode kind id n emit incoming after err flags payload
 if len(parts)!=14: raise ValueError('目标 group 字段数不符')
 kind,id_,n,emit,incoming,values,active=spec
 try:
  observed=(int(parts[1]),int(parts[2]),int(parts[3]),int(parts[4]),parts[5],int(parts[6]),int(parts[7]),int(parts[8]),int(parts[9]))
  after=int(parts[10]);err=int(parts[11]);flags=int(parts[12])
 except ValueError: raise ValueError('group 整数字段非法') from None
 if observed!=(iface,lmul,rm,kmode,kind,id_,n,emit,incoming):
  raise ValueError(f'group 次序、n、输入数量、掩码模式或 frm 不符: {observed}')
 if after!=rm or not 0<=flags<=31: raise ValueError('group frm 恢复或粘滞位数量不符')
 payload=parts[13]
 if len(payload)!=16*n or not re.fullmatch('[0-9a-f]+',payload): raise ValueError('目标位串长度不符、截断或非法')
 if len(values)!=n: raise ValueError('观察侧输入数量不符')
 ys=[]
 for i,(wantx,wantz) in enumerate(values):
  chunk=payload[i*16:(i+1)*16]
  x=int(chunk[:8],16);y=int(chunk[8:],16)
  if x!=wantx: raise ValueError(f'sinf: {kind}{id_}:{i} 输入位不符')
  ys.append(y)
 row=dict(function=SINF,interface=SINF_IFACE_TEXT[iface],lmul=lmul,frm=rm,kind=kind,group_id=id_,
          n=n,emitted=emit,incoming_vl=incoming,frm_after=after,flags=flags,errno=err,mask_mode=kmode)
 return row,ys


def _analyze_sinf(it,headers,lane_writer,group_writer,semantic_source,manifest,group_sink,expected_tls,
                  cells,semantic_mixed,semantic_ivs,mask_samples,coverage_rows):
 corpus=oracle(headers,SINF);_,sem=semantics(SINF,semantic_source)
 if manifest is None: raise ValueError('sinf 分析缺少冻结 manifest')
 if len(manifest)!=len(corpus[0]) or [row['x_bits'] for row in manifest]!=list(corpus[0]):
  raise ValueError('sinf manifest 与冻结语料头顺序不一致')
 if not cells: raise ValueError('sinf 分析缺少格列表')
 if (len(sem),5)!=(len(SINF_SEMANTICS),5): raise ValueError('sinf 语义表或 frm 数量不符')
 tls=get_record(it,'RA_TLS')
 if len(tls)!=8 or tls[1]!=SINF: raise ValueError('TLS 记录缺失或函数不符')
 try: tp,base,anchor,anchor_value,actual,reported=map(int,tls[2:])
 except ValueError: raise ValueError('TLS 记录非整数') from None
 if not (tp==base==anchor and base>0 and anchor_value==1 and actual==reported==expected_tls):
  raise ValueError('TLS 基址、anchor 或 errno 偏移与最终 ELF 不符')
 config=get_record(it,'RA_CONFIG')
 if len(config)!=6 or config[1]!=SINF: raise ValueError('目标配置缺失或函数不符')
 try: vlenb,count,ns,limit=map(int,config[2:])
 except ValueError: raise ValueError('目标配置非整数') from None
 if vlenb<16 or vlenb>2048 or vlenb&(vlenb-1) or 2*vlenb//4>512 or (count,ns,limit)!=(len(corpus[0]),len(sem),0):
  raise ValueError('VLEN、数量、语义数量或阈值与冻结配置不符')
 segments=[row['class_'] or SINF_STATE_SEGMENT for row in manifest]
 total_groups=total_values=0
 for iface,lmul,mask in cells:
  full=4*lmul if iface else lmul*vlenb//4
  if full*4>512: raise ValueError('格 lane 数超出观察缓冲')
  counters={}
  def bucket(segment):
   return counters.setdefault(segment,dict(expected_calls=0,observed_calls=0,expected_lanes=0,observed_lanes=0))
  for kmode in SINF_PASS_KINDS[mask]:
   for rm in range(5):
    for spec in sinf_cell_groups(iface,lmul,full,corpus,sem,kmode,semantic_mixed,semantic_ivs,mask_samples):
     row,ys=parse_sinf_group(get_record(it,'RA_GROUP'),iface,lmul,rm,kmode,spec)
     group_writer.writerow(row)
     if group_sink is not None: group_sink.append(row)
     total_groups+=1
     kind,id_,n,emit,incoming,values,active=spec
     segment=SINF_STATE_SEGMENT if kind=='S' else segments[id_]
     entry=bucket(segment);entry['expected_calls']+=1;entry['observed_calls']+=1
     if kind=='C':
      emitted=emit
      entry['expected_lanes']+=emitted;entry['observed_lanes']+=emitted;total_values+=emitted
      for i in range(emitted):
       lane_writer.writerow((SINF,SINF_IFACE_TEXT[iface],lmul,manifest[id_+i]['sample_id'],rm,
                             f'{values[i][0]:08x}','',f'{ys[i]:08x}','','',
                             mask,SINF_PASS_NAMES[kmode],'1'))
     elif kind=='M' and kmode==2:
      # Alternating-mask evidence: active lanes must reproduce the all-active
      # output bit for bit, inactive lanes are unspecified and never judged.
      for i in range(n):
       sample=manifest[id_+i if id_+i<len(manifest) else len(manifest)-1]['sample_id']
       lane_writer.writerow((SINF,SINF_IFACE_TEXT[iface],lmul,sample,rm,
                             f'{values[i][0]:08x}','',f'{ys[i]:08x}','','',
                             mask,SINF_PASS_NAMES[kmode],str(active[i])))
  for segment,entry in counters.items():
   status='complete' if entry['expected_calls']==entry['observed_calls'] and entry['expected_lanes']==entry['observed_lanes'] else 'fail'
   coverage_rows.append(dict(function=SINF,interface=SINF_IFACE_TEXT[iface],lmul=str(lmul),
                             mask=mask,segment=segment,
                             expected_calls=str(entry['expected_calls']),observed_calls=str(entry['observed_calls']),
                             expected_lanes=str(entry['expected_lanes']),observed_lanes=str(entry['observed_lanes']),
                             status=status))
 complete=get_record(it,'RA_COMPLETE')
 if len(complete)!=5 or complete[1]!=SINF or complete[2:]!=[str(total_groups),str(total_values),'0']:
  raise ValueError('目标完成计数或失败数不符')
 try: extra=next(it)
 except StopIteration: extra=None
 if extra is not None: raise ValueError(f'完成标记后仍有记录: {extra[:120]}')
 return vlenb,total_groups,total_values


def analyze_function(fn,path,headers,lane_writer,group_writer,stats,pairs,expected_tls,semantic_source=None,samples=None,nx_only=False,manifest=None,sinf_groups=None,cells=None,semantic_mixed=2,semantic_ivs=4,mask_samples=16,coverage_rows=None,lmuls=None):
 # 发生错误时立刻关闭持有 UART 文件的生成器，避免 NFS .nfs 临时文件残留。
 with closing(records(path)) as it:
  if fn==SINF:
   return _analyze_sinf(it,headers,lane_writer,group_writer,semantic_source,manifest,sinf_groups,
                        expected_tls,cells,semantic_mixed,semantic_ivs,mask_samples,coverage_rows)
  return _analyze_function(fn,it,headers,lane_writer,group_writer,stats,pairs,expected_tls,semantic_source,samples,nx_only,manifest,sinf_groups,lmuls,coverage_rows)


def _analyze_function(fn,it,headers,lane_writer,group_writer,stats,pairs,expected_tls,semantic_source,samples,nx_only=False,manifest=None,sinf_groups=None,lmuls=None,coverage_rows=None):
 corpus=subset(oracle(headers,fn),sample_count(fn,samples));_,sem=semantics(fn,semantic_source)
 width=32 if fn in ('expf','logf',SINF)+CELL_FUNCTIONS else 64; digits=width//4
 modes=range(1 if samples is not None else 5)
 cell=fn in CELL_FUNCTIONS
 if cell:
  if not lmuls: raise ValueError(f'{fn} 分析缺少 LMUL 列表')
  if list(modes)!=list(range(1)): raise ValueError(f'{fn} 单格采集只允许 RNE（--samples）')
  if (len(sem),CELL_SEMANTIC_MIXED,CELL_SEMANTIC_IVS)!=(14,1,4): raise ValueError(f'{fn} 语义表或探针档位不符')
 if fn==SINF:
  if manifest is None: raise ValueError('sinf 分析缺少冻结 manifest')
  if len(manifest)!=len(corpus[0]) or [row['x_bits'] for row in manifest]!=list(corpus[0]):
   raise ValueError('sinf manifest 与冻结语料头顺序不一致')
  if (len(sem),modes.stop)!=(len(SINF_SEMANTICS),5): raise ValueError('sinf 语义表或 frm 数量不符')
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
 for iface in range(1 if (nx_only or fn==SINF) else 2):
  for m in (lmuls if cell else ((1,) if fn==SINF else (1,2))):
   runs=[];semantic_samples=None;counted=dict(calls=0,lanes=0,sem_calls=0)
   for rm in modes:
    values=array.array('I' if width==32 else 'Q'); special=[];descriptors=[]
    for spec in expected_groups(fn,iface,m,vlenb,corpus,sem,FIXTURES[fn][1],
                                CELL_SEMANTIC_MIXED if cell else 2,CELL_SEMANTIC_IVS if cell else 4):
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
    full=m*vlenb//width;sample_n=len(corpus[0]);mode_n=len(modes)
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
     if fn==SINF:
      # Phase1 has no frozen numeric reference by design; the strict gate
      # computes truth from x_bits, so only raw bit identity is recorded here.
      ds.append(None)
      lane_writer.writerow((fn,interface,'1',manifest[i]['sample_id'],rm,f'{x:0{digits}x}','',f'{y:0{digits}x}','',''))
      continue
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
    if fn==SINF: continue  # semantic probes are state evidence, not gate lanes
    for rm,(_,ys) in enumerate(runs):
     lane_writer.writerow((fn,interface,m,sid,rm,f'{x:0{digits}x}',f'{z:0{digits}x}' if fn in BINARY_FUNCTIONS else '',f'{ys[i]:0{digits}x}','',''))
   for c in counters:
    c['mean_ulp']=format(c['sum_ulp']/c['finite_n'],'.9g') if c['finite_n'] else ''
    c['max_ulp']=c['max_ulp'] if c['finite_n'] else ''
    stats.append(c)
   pairs.extend(compar)
 complete=get_record(it,'RA_COMPLETE')
 if len(complete)!=5 or complete[1]!=fn or complete[2:]!=[str(total_groups),str(total_values),'0']: raise ValueError('目标完成计数或失败数不符')
 try: extra=next(it)
 except StopIteration: extra=None
 if extra is not None: raise ValueError(f'完成标记后仍有记录: {extra[:120]}')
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
 sinf=fs==[SINF];manifest=None;cell=any(f in CELL_FUNCTIONS for f in fs);cell_lmuls=None
 samples=int(plan[0]['samples']) if plan[0]['samples'] else None
 nx_raw=plan[0].get('nx_only','0')
 if nx_raw not in ('0','1'): raise ValueError(f'计划 nx_only 必须为 0 或 1，得到 {nx_raw!r}')
 nx_only=nx_raw=='1'
 if nx_only and samples is None: raise ValueError('计划 --nx-only 缺少 --samples')
 if nx_only and any(f not in EXTRA_FUNCTIONS+CELL_FUNCTIONS for f in fs): raise ValueError('计划 --nx-only 只允许四函数或 cosf')
 if any(f in EXTRA_FUNCTIONS for f in fs) and not nx_only: raise ValueError('计划四函数缺少 --nx-only')
 if cell:
  if len(fs)!=1 or not nx_only: raise ValueError('计划 cosf 单格采集必须单独 --nx-only')
  raw=plan[0].get('lmuls','')
  if not raw: raise ValueError('计划缺少单格 LMUL 列表')
  cell_lmuls=parse_lmuls(raw)
 elif plan[0].get('lmuls'): raise ValueError('计划 LMUL 列表只用于 cosf 单格采集')
 sinf_cells=None;semantic_mixed=2;semantic_ivs=4;mask_samples=16
 if sinf:
  plan_dir=plan[0].get('sinf_plan_dir','')
  if not plan_dir: raise ValueError('计划缺少 sinf manifest 目录')
  if nx_only or samples is not None: raise ValueError('sinf 计划不应带 --nx-only/--samples')
  spec=apply_sinf_corpus(sinf_corpus_spec(pilot_plan_dir(plan_dir)))
  sinf_cells=parse_sinf_cells(plan[0].get('sinf_cells') or 'variable-m1-unmasked')
  try:
   semantic_mixed=int(plan[0].get('sinf_semantic_mixed') or 2)
   semantic_ivs=int(plan[0].get('sinf_semantic_ivs') or 4)
   mask_samples=int(plan[0].get('sinf_mask_samples') or 16)
  except ValueError: raise ValueError('计划 sinf 语义探针/掩码段档位非法') from None
  if not 1<=mask_samples<=1024: raise ValueError('计划 sinf 掩码段样本上限非法')
  if semantic_mixed not in (0,1,2) or semantic_ivs not in (1,2,4): raise ValueError('计划 sinf 语义探针档位非法')
  if plan[0].get('corpus_id') and plan[0]['corpus_id']!=spec['corpus_id']: raise ValueError('计划语料身份与 manifest 声明不符')
  manifest=load_sinf_manifest(pilot_plan_dir(plan_dir),segments=spec['segments'].split(';'))
  if pilot_plan_digest(plan_dir)!=plan[0].get('pilot_plan_sha256'): raise ValueError('pilot plan 摘要与运行记录不符')
  check_sinf_header(headers,manifest)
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
 output.mkdir(parents=True);stats=[];paired=[];coverage=[];sinf_groups=[] if sinf else None
 # .partial suffix makes a killed or rejected analysis visibly incomplete.
 lanes=output/'lanes.csv.gz.partial';groups=output/'groups.csv.gz.partial'
 with gzip.open(lanes,'xt',newline='',encoding='ascii') as l, gzip.open(groups,'wt',newline='',encoding='ascii') as g:
  lw=csv.writer(l);lw.writerow(SINF_LANE_FIELDS if sinf else LANE_FIELDS);gw=csv.DictWriter(g,fieldnames=GROUP_FIELDS);gw.writeheader()
  for f in fs:
   expected_tls=checked_tls(rd,f,ids,cmd)
   vlenb,ncases,nvalues=analyze_function(f,paths[f],snapshots['oracle-'+f].parent,lw,gw,stats,paired,expected_tls,snapshots['semantic-'+f],samples,nx_only,manifest,sinf_groups,
                     cells=sinf_cells,semantic_mixed=semantic_mixed,semantic_ivs=semantic_ivs,
                     mask_samples=mask_samples,coverage_rows=coverage,lmuls=cell_lmuls)
   if sinf:
    for row in coverage:
     row['pilot_plan_sha256']=plan[0]['pilot_plan_sha256']
   else:
    coverage.append(dict(function=f,vlenb=vlenb,groups=ncases,emitted_lanes=nvalues,corpus_samples=sample_count(f,samples)))
 for row in ids: identity_path(row,rd)
 check_observer(observer_sha)
 for row in cmd:
  if row['label'].startswith(('nemu-','tls-final-')): check_streams(row)
 stat_fields=('function','interface','lmul','frm','n','finite_n','nonfinite_n','exact_bits','max_ulp','mean_ulp','sum_ulp','ulp0','ulp1','ulp2','ulp3','ulp4plus','historic_predicate_exceeded',
              'ref_pos_zero','ref_neg_zero','ref_pos_inf','ref_neg_inf','ref_nan','got_pos_zero','got_neg_zero','got_pos_inf','got_neg_inf','got_nan',
              'zero_ref_exact_bits','inf_ref_exact_bits','nan_ref_exact_bits','nan_ref_got_nan')
 csv_write(output/'summary.csv',stat_fields,stats)
 csv_write(output/'paired.csv',('function','interface','lmul','frm','paired_finite','closer_to_rne_reference','equal_distance','farther_from_rne_reference','nonfinite_unpaired'),paired)
 if sinf:
  if not coverage: raise ValueError('sinf 采集没有任何格/语料段覆盖行')
  for row in coverage:
   if row['status']!='complete': raise ValueError(f"sinf 采集覆盖不完整: {row['interface']}-m{row['lmul']}-{row['mask']}/{row['segment']}")
  csv_write(output/'coverage.csv',SINF_COVERAGE_FIELDS,coverage)
  csv_write(output/'states.csv',SINF_STATE_FIELDS,sinf_state_rows(sinf_groups))
 elif cell:
  if not coverage: raise ValueError('cosf 单格采集没有任何覆盖行')
  for row in coverage:
   if row['status']!='complete': raise ValueError(f"cosf 采集覆盖不完整: {row['interface']}-m{row['lmul']}/{row['segment']}")
  csv_write(output/'coverage.csv',CELL_COVERAGE_FIELDS,coverage)
 else:
  csv_write(output/'coverage.csv',('function','vlenb','groups','emitted_lanes','corpus_samples'),coverage)
 csv_write(output/'execution.csv',EXEC_FIELDS,executions)
 execution_sha=sha(output/'execution.csv')
 lanes.rename(output/'lanes.csv.gz');groups.rename(output/'groups.csv.gz')
 archive=next(r for r in ids if r['role']=='archive')
 if sinf:
  # Gate contract roles only: the strict judge re-derives truth and thresholds;
  # gate_status here is the collection gate (build/execute/frame checks), never
  # a numeric verdict.
  instr=sum(int(row['guest_instructions']) for row in executions)
  rows=[dict(role='pilot_plan_sha256',value=plan[0]['pilot_plan_sha256']),
        dict(role='lanes_sha256',value=sha(output/'lanes.csv.gz')),
        dict(role='coverage_sha256',value=sha(output/'coverage.csv')),
        dict(role='groups_sha256',value=sha(output/'groups.csv.gz')),
        dict(role='states_sha256',value=sha(output/'states.csv')),
        dict(role='identity_sha256',value=sinf_identity_digest(ids,plan[0]['pilot_plan_sha256'])),
        dict(role='observer_sha256',value=observer_sha),
        dict(role='environment_sha256',value=env_digest),
        dict(role='run_role',value=plan[0]['role']),dict(role='functions',value='sinf'),
        dict(role='gate_status',value='pass'),dict(role='instr_count',value=str(instr)),
        dict(role='instr_cap',value=str(int(plan[0]['max_instr'])))]
 elif cell:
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
 if len(out)!=len(rows) or set(out)!=expected: raise ValueError('分析完成清单不完整')
 for role,name in files:
  if sha(directory/name)!=out[role+'_sha256']: raise ValueError('分析数据身份变化: '+name)
 return out


def compare(args):
 first=args.baseline.resolve();second=args.candidate.resolve();out=args.output.resolve()
 if out.exists(): raise ValueError('比较输出不得覆盖')
 for directory in (first,second):
  roles={row['role']:row['value'] for row in read_csv(directory/'COMPLETE.csv')}
  if roles.get('functions')==SINF: raise ValueError('sinf 数值判定用 mpfr_accuracy.py --sinf-gate；compare 不适用')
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
 r.add_argument('--nx-only',action='store_true',help='四函数 atan/atan2/acos/log10 的真实 Nx m1/m2 限额 RNE，或 cosf 的 Nx 单格采集；必须与 --samples 同用')
 r.add_argument('--lmuls',default=None,help='cosf 单格采集的 LMUL 子集，如 1 或 1,2,4,8（只用于 --nx-only --samples cosf）')
 r.add_argument('--sinf-plan-dir',type=Path,help='sinf 冻结 manifest 目录（README.md/p1-run-params.csv/p1-samples.csv）')
 r.add_argument('--sinf-cells',default='variable-m1-unmasked',help='sinf 采集格列表（如 variable-m1-unmasked,fixed-m8-masked）')
 r.add_argument('--sinf-semantic-mixed',type=int,default=2,choices=(0,1,2),help='sinf 语义探针档：0=不采（仅链路冒烟）1=单值 2=单值+轮转')
 r.add_argument('--sinf-semantic-ivs',type=int,default=4,choices=(1,2,4),help='sinf 语义探针的 entering-vl 档')
 r.add_argument('--sinf-mask-samples',type=int,default=16,help='交替/全零掩码语义采集最多覆盖的样本数（默认 16）')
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
