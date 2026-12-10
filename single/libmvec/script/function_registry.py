"""Single source of truth for benchmark function registration.

Per-function capabilities (build families, latency protocol flags, accuracy
corpora and gates) live in registry/functions.json.
Scripts and host tests select by role or capability instead of carrying their
own copies of a function name, so adding a migrated function means editing the
JSON once.

The loader validates the schema and cross-references at import time: an
inconsistent registry fails loudly instead of silently changing a gate.
"""
from __future__ import annotations

import json
from pathlib import Path
from types import MappingProxyType

SCHEMA = 1
DATA_PATH = Path(__file__).resolve().parent.parent / 'registry' / 'functions.json'
_THRESHOLDS = ('cos', 'exp', 'log')
_SEMANTIC_MODELS = ('default', 'exp')
_SECTIONS = ('trig', 'pow', 'unit_single', 'unit_double')
_GROUPS = ('trig', 'pow', 'unit')
_BUILD_KEYS = ('perf', 'binary', 'new_only', 'gcc_abi')
_LATENCY_KEYS = ('paired', 'f32', 'latency_only', 'auto')
_ACCURACY_KEYS = ('cell', 'legacy', 'extra')


def _require(condition, message):
    if not condition:
        raise RuntimeError('registry/functions.json: ' + message)


def _require_mapping(value, keys, where):
    _require(isinstance(value, dict), where + ' must be an object')
    for key in keys:
        _require(isinstance(value.get(key), bool), where + '.' + key + ' must be a boolean')


def _require_sha(value, where):
    _require(isinstance(value, str) and len(value) == 64, where + ' must be a 64-hex string')
    _require(all(ch in '0123456789abcdef' for ch in value), where + ' must be lowercase hex')


def _validate_fixture(value, where):
    _require(isinstance(value, dict), where + ' must be an object')
    _require(isinstance(value.get('header'), str) and value['header'], where + '.header must be a file name')
    _require(isinstance(value.get('count'), int) and value['count'] > 0, where + '.count must be positive')
    _require(isinstance(value.get('limit'), int) and value['limit'] >= 0, where + '.limit must be non-negative')
    _require_sha(value.get('sha256'), where + '.sha256')


def _validate_cell(cell, function):
    where = 'functions[' + function + '].cell'
    _require(isinstance(cell, dict), where + ' must be an object')
    _validate_fixture(cell.get('fixture'), where + '.fixture')
    _require(isinstance(cell.get('count_macro'), str) and cell['count_macro'], where + '.count_macro')
    for key in ('x_array', 'ref_array'):
        _require(isinstance(cell.get(key), str) and cell[key], where + '.' + key)
    for key in ('manifest', 'semantics'):
        _require(cell.get(key) is None or (isinstance(cell[key], str) and cell[key]),
                 where + '.' + key + ' must be a file name or null')
    for key in ('hard_gate',):
        _require(isinstance(cell.get(key), bool), where + '.' + key + ' must be a boolean')
    _require(cell.get('state_model') in _THRESHOLDS, where + '.state_model must be one of ' + ','.join(_THRESHOLDS))
    _require(cell.get('semantic_model') in _SEMANTIC_MODELS,
             where + '.semantic_model must be one of ' + ','.join(_SEMANTIC_MODELS))
    _require(isinstance(cell.get('truth'), str) and cell['truth'], where + '.truth')


def _validate_accuracy(accuracy, function):
    where = 'functions[' + function + '].accuracy'
    has_corpus = accuracy['legacy'] or accuracy['extra']
    _require(not (accuracy['cell'] and has_corpus),
             where + ': cell and legacy/extra are mutually exclusive')
    if not has_corpus:
        _require('fixture' not in accuracy and 'arrays' not in accuracy,
                 where + ': fixture/arrays require legacy or extra')
        return
    if 'fixture' not in accuracy:
        # The corpus is generated and supplied explicitly by the caller; an
        # external corpus has no repository-pinned header identity.
        _require('arrays' not in accuracy and 'perf_sha256' not in accuracy,
                 where + ': fixture is required for repository-pinned corpora')
        return
    _validate_fixture(accuracy.get('fixture'), where + '.fixture')
    arrays = accuracy.get('arrays')
    _require(isinstance(arrays, dict), where + '.arrays must be an object')
    for key in ('input', 'reference'):
        _require(isinstance(arrays.get(key), str) and arrays[key], where + '.arrays.' + key)
    _require(arrays.get('second') is None or (isinstance(arrays['second'], str) and arrays['second']),
             where + '.arrays.second must be a file name or null')
    if 'perf_sha256' in accuracy:
        _require_sha(accuracy['perf_sha256'], where + '.perf_sha256')


def _validate_gate(gate, function):
    where = 'functions[' + function + '].gate'
    _require(isinstance(gate, dict), where + ' must be an object')
    _validate_fixture(gate.get('fixture'), where + '.fixture')
    for key in ('count_macro', 'limit_macro', 'semantic_unit', 'oracle_x', 'oracle_ref', 'physical_unit'):
        _require(isinstance(gate.get(key), str) and gate[key], where + '.' + key)
    _require(isinstance(gate.get('kind'), int) and 1 <= gate['kind'] <= 6, where + '.kind must be 1..6')
    for key in ('single', 'binary', 'array_case', 'nx_case', 'log_input', 'cos_case'):
        _require(isinstance(gate.get(key), bool), where + '.' + key + ' must be a boolean')
    _require(gate.get('semantic_section') in _SECTIONS,
             where + '.semantic_section must be one of ' + ','.join(_SECTIONS))
    _require(gate.get('group') in _GROUPS, where + '.group must be one of ' + ','.join(_GROUPS))
    _require(isinstance(gate.get('semantic_pairs'), int) and gate['semantic_pairs'] > 0,
             where + '.semantic_pairs must be a positive integer')


def _validate(raw):
    _require(isinstance(raw, dict), 'root must be an object')
    _require(raw.get('schema') == SCHEMA, 'schema must be ' + str(SCHEMA))
    order = raw.get('order')
    _require(isinstance(order, list) and order and all(isinstance(n, str) and n for n in order),
             'order must be a non-empty list of names')
    functions = raw.get('functions')
    _require(isinstance(functions, list) and functions, 'functions must be a non-empty list')
    records = {}
    for record in functions:
        _require(isinstance(record, dict), 'functions[] must be objects')
        name = record.get('name')
        _require(isinstance(name, str) and name, 'functions[].name must be a non-empty string')
        _require(name not in records, 'duplicate function ' + name)
        _require(isinstance(record.get('sew'), int) and record['sew'] in (32, 64),
                 name + '.sew must be 32 or 64')
        lmuls = record.get('lmuls')
        _require(isinstance(lmuls, list) and lmuls and all(isinstance(l, int) and l >= 1 for l in lmuls),
                 name + '.lmuls must be positive integers')
        _require(lmuls == sorted(set(lmuls)), name + '.lmuls must be strictly increasing')
        _require_mapping(record.get('build'), _BUILD_KEYS, name + '.build')
        _require_mapping(record.get('latency'), _LATENCY_KEYS, name + '.latency')
        _require_mapping(record.get('accuracy'), _ACCURACY_KEYS, name + '.accuracy')
        _validate_accuracy(record['accuracy'], name)
        if record['accuracy']['cell']:
            _validate_cell(record.get('cell'), name)
        if record.get('gate') is not None:
            _validate_gate(record['gate'], name)
        records[name] = record
    _require(len(order) == len(set(order)) and set(order) == set(records),
             'order must list every function exactly once')
    gate_order = raw.get('gate_order')
    _require(isinstance(gate_order, list) and gate_order and len(gate_order) == len(set(gate_order)),
             'gate_order must be a non-empty unique list')
    _require(set(gate_order) <= set(records), 'gate_order names unknown functions')
    for name in gate_order:
        _require(records[name].get('gate') is not None, name + ' is in gate_order without a gate record')
    for name in records:
        _require((records[name].get('gate') is not None) == (name in gate_order),
                 name + ': gate record and gate_order membership must agree')
        gate = records[name].get('gate')
        if gate is not None:
            _require(records[name]['build']['binary'] == gate['binary'],
                     name + ': build.binary and gate.binary must agree')
    roles = raw.get('roles')
    _require(isinstance(roles, dict), 'roles must be an object')
    required_roles = ('cell_baseline', 'cell_directed', 'cell_peer', 'candidate', 'candidate_alt', 'paired', 'paired_peer')
    for key in required_roles:
        _require(roles.get(key) in records, 'roles.' + key + ' must name a registered function')
    for key in ('cell_baseline', 'cell_directed', 'cell_peer'):
        _require(records[roles[key]]['accuracy']['cell'], 'roles.' + key + ' must be a cell function')
    for key in ('paired', 'paired_peer'):
        _require(records[roles[key]]['latency']['paired'], 'roles.' + key + ' must be a paired function')
    _require(roles['cell_baseline'] != roles['cell_directed'], 'cell roles must be distinct')
    return records, order, gate_order, roles


_RECORDS, _ORDER, _GATE_ORDER, _ROLES = _validate(json.loads(DATA_PATH.read_text(encoding='utf-8')))

CAPABILITIES = MappingProxyType(_RECORDS)
ROLES = MappingProxyType(dict(_ROLES))
ORDER = tuple(_ORDER)
ALL_FUNCTIONS = ORDER
GATE_FUNCTIONS = tuple(_GATE_ORDER)


def capability(name):
    try:
        return CAPABILITIES[name]
    except KeyError:
        raise KeyError('unregistered function: ' + str(name)) from None


def role(name):
    try:
        return ROLES[name]
    except KeyError:
        raise KeyError('undefined role: ' + str(name)) from None


def function_sew(name):
    return capability(name)['sew']


def entry_symbol(function, lmul, binary=None):
    """Vector entry symbol for one function and LMUL, with the arity mangling."""
    if binary is None:
        binary = capability(function)['build']['binary']
    return '_ZGV%dNx%s_%s' % (lmul, 'vv' if binary else 'v', function)


def cell_lmuls(function):
    return tuple(capability(function)['lmuls'])


def cell_symbols(function):
    return tuple(entry_symbol(function, lmul) for lmul in cell_lmuls(function))


def gate_fixture(function):
    return GATE_FIXTURES[function]


BUILD_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['build']['perf'])
BINARY_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['build']['binary'])
NEW_ONLY_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['build']['new_only'])
GCC_ABI_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['build']['gcc_abi'])
PERF_FUNCTIONS = BUILD_FUNCTIONS

PAIRED_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['latency']['paired'])
PAIRED_F32_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['latency']['f32'])
PAIRED_LATENCY_ONLY_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['latency']['latency_only'])
PAIRED_AUTO_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['latency']['auto'])

ACCURACY_LEGACY_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['accuracy']['legacy'])
ACCURACY_EXTRA_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['accuracy']['extra'])
ACCURACY_CELL_FUNCTIONS = tuple(n for n in ORDER if _RECORDS[n]['accuracy']['cell'])
ACCURACY_CORPUS_FUNCTIONS = ACCURACY_LEGACY_FUNCTIONS + ACCURACY_EXTRA_FUNCTIONS
ACCURACY_PINNED_FUNCTIONS = tuple(
    n for n in ACCURACY_CORPUS_FUNCTIONS if 'fixture' in _RECORDS[n]['accuracy'])
ACCURACY_EXTERNAL_FUNCTIONS = tuple(
    n for n in ACCURACY_CORPUS_FUNCTIONS if n not in ACCURACY_PINNED_FUNCTIONS)
ACCURACY_ARRAYS = MappingProxyType({
    n: (_RECORDS[n]['accuracy']['arrays']['input'],
        _RECORDS[n]['accuracy']['arrays']['second'],
        _RECORDS[n]['accuracy']['arrays']['reference'])
    for n in ACCURACY_PINNED_FUNCTIONS})
ACCURACY_FIXTURES = MappingProxyType({
    n: (_RECORDS[n]['accuracy']['fixture']['header'],
        _RECORDS[n]['accuracy']['fixture']['count'],
        _RECORDS[n]['accuracy']['fixture']['limit'],
        _RECORDS[n]['accuracy']['fixture']['sha256'])
    for n in ACCURACY_PINNED_FUNCTIONS})
ACCURACY_UNIT = MappingProxyType({
    n: (_RECORDS[n]['accuracy']['fixture']['header'],
        _RECORDS[n]['accuracy']['fixture']['count'],
        _RECORDS[n]['accuracy']['fixture']['sha256'],
        _RECORDS[n]['accuracy']['arrays']['input'],
        _RECORDS[n]['accuracy']['arrays']['second'],
        _RECORDS[n]['accuracy']['arrays']['reference'])
    for n in ACCURACY_PINNED_FUNCTIONS})

CELL_LMULS = tuple(sorted({lmul for n in ACCURACY_CELL_FUNCTIONS for lmul in _RECORDS[n]['lmuls']}))
CELL_COUNT_MACROS = MappingProxyType({n: _RECORDS[n]['cell']['count_macro'] for n in ACCURACY_CELL_FUNCTIONS})
CELL_ARRAYS = MappingProxyType({n: (_RECORDS[n]['cell']['x_array'], _RECORDS[n]['cell']['ref_array'])
                                for n in ACCURACY_CELL_FUNCTIONS})
CELL_FIXTURES = MappingProxyType({
    n: (_RECORDS[n]['cell']['fixture']['header'], _RECORDS[n]['cell']['fixture']['count'],
        _RECORDS[n]['cell']['fixture']['limit'], _RECORDS[n]['cell']['fixture']['sha256'])
    for n in ACCURACY_CELL_FUNCTIONS})
CELL_CORPUS = MappingProxyType({
    n: (_RECORDS[n]['cell']['fixture']['header'], _RECORDS[n]['cell']['fixture']['count'],
        _RECORDS[n]['cell']['fixture']['sha256'])
    for n in ACCURACY_CELL_FUNCTIONS})
CELL_CORPUS_ARRAYS = CELL_ARRAYS
CELL_CORPUS_MANIFEST = MappingProxyType({n: _RECORDS[n]['cell']['manifest'] for n in ACCURACY_CELL_FUNCTIONS
                                         if _RECORDS[n]['cell']['manifest']})
CELL_CORPUS_SEMANTICS = MappingProxyType({n: _RECORDS[n]['cell']['semantics'] for n in ACCURACY_CELL_FUNCTIONS
                                          if _RECORDS[n]['cell']['semantics']})
CELL_MANIFEST = CELL_CORPUS_MANIFEST[ROLES['cell_baseline']]
CELL_SEMANTICS = CELL_CORPUS_SEMANTICS[ROLES['cell_baseline']]
CELL_DIRECTED_FUNCTIONS = tuple(n for n in ACCURACY_CELL_FUNCTIONS if _RECORDS[n]['cell']['hard_gate'])
CELL_HARD_GATE = frozenset(CELL_DIRECTED_FUNCTIONS)
CELL_STATE_MODEL = MappingProxyType({n: _RECORDS[n]['cell']['state_model'] for n in ACCURACY_CELL_FUNCTIONS})
CELL_SEMANTIC_MODEL = MappingProxyType({n: _RECORDS[n]['cell']['semantic_model'] for n in ACCURACY_CELL_FUNCTIONS})
CELL_TRUTH = MappingProxyType({n: _RECORDS[n]['cell']['truth'] for n in ACCURACY_CELL_FUNCTIONS})
CELL_SPEC = MappingProxyType({
    n: dict(count=_RECORDS[n]['cell']['count_macro'], x=_RECORDS[n]['cell']['x_array'],
            ref=_RECORDS[n]['cell']['ref_array'], sym=cell_symbols(n))
    for n in ACCURACY_CELL_FUNCTIONS})
TRUTH_SYMBOL = dict(CELL_TRUTH)

GATE_FIXTURES = MappingProxyType({
    n: (_RECORDS[n]['gate']['fixture']['header'], _RECORDS[n]['gate']['fixture']['count'],
        _RECORDS[n]['gate']['fixture']['limit'], _RECORDS[n]['gate']['fixture']['sha256'])
    for n in GATE_FUNCTIONS})
GATE = MappingProxyType({n: _RECORDS[n]['gate'] for n in GATE_FUNCTIONS})
