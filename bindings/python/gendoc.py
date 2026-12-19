#!/usr/bin/env python3
# Generate, from the minicpp module itself (the signatures and docstrings pybind11 embeds):
#   --pyi FILE     type stubs (minicpp.pyi), for editors and type checkers;
#   --api-dir DIR  the API reference pages of the Sphinx documentation (docs/python).
# No third-party package is needed. Run with the module on PYTHONPATH:
#   PYTHONPATH=build/bindings/python python3 bindings/python/gendoc.py --pyi minicpp.pyi
import argparse
import enum
import inspect
import os
import re
import sys
import textwrap

import minicpp

MOD = 'minicpp.'


class Overload:
    """One overload: its parameters (name, type, default) and return type as text, and its prose."""

    def __init__(self, params, ret, prose):
        self.params = params
        self.ret = ret
        self.prose = prose


def splitTop(s, sep=','):
    """Split s on sep, outside brackets."""
    parts, depth, cur = [], 0, ''
    for ch in s:
        if ch in '[(':
            depth += 1
        elif ch in '])':
            depth -= 1
        if ch == sep and depth == 0:
            parts.append(cur)
            cur = ''
        else:
            cur += ch
    if cur.strip():
        parts.append(cur)
    return [p.strip() for p in parts]


def parseSignature(name, sig):
    """name(a: T, b: U = d) -> R  ->  ([(a, T, None), (b, U, d)], R)"""
    inner = sig[len(name) + 1:]
    depth, i = 1, 0
    while depth:
        depth += {'(': 1, ')': -1}.get(inner[i], 0)
        i += 1
    args, rest = inner[:i - 1], inner[i:]
    ret = rest.split('->', 1)[1].strip() if '->' in rest else 'None'
    params = []
    for p in splitTop(args):
        default = None
        if '=' in p and ':' in p:
            p, default = [x.strip() for x in p.rsplit('=', 1)]
        if ':' in p:
            pname, ptype = [x.strip() for x in p.split(':', 1)]
        else:
            pname, ptype = p, None
        params.append((pname, ptype, default))
    return params, ret


def overloads(name, doc):
    """The overloads of a pybind11 function or method, from its docstring."""
    sig = re.compile(r'^(?:\d+\. )?' + re.escape(name) + r'\(')
    blocks = []
    for line in (doc or '').splitlines():
        s = line.rstrip()
        if sig.match(s.strip()) and not s.strip().startswith(name + '(*args, **kwargs)'):
            blocks.append([re.sub(r'^\d+\. ', '', s.strip()), []])
        elif blocks and s.strip() != 'Overloaded function.':
            blocks[-1][1].append(s)
    result = []
    for s, prose in blocks:
        params, ret = parseSignature(name, s)
        result.append(Overload(params, ret, textwrap.dedent('\n'.join(prose)).strip()))
    return result


def isMethod(member):
    return type(member).__name__ == 'instancemethod'


def members(cls):
    """(name, kind, object) of a class's own documented members, in definition order."""
    for name, member in vars(cls).items():
        if name.startswith('_') and name != '__init__' and not name.startswith('__'):
            continue
        if isinstance(member, property):
            yield name, 'property', member
        elif isMethod(member):
            yield name, 'method', member


def moduleContents():
    classes, functions = [], []
    for name in dir(minicpp):
        if name.startswith('_'):
            continue
        obj = getattr(minicpp, name)
        if inspect.isclass(obj):
            classes.append((name, obj))
        elif callable(obj):
            functions.append((name, obj))
    return classes, functions


def ownBases(cls):
    return [b.__name__ for b in cls.__bases__ if b.__module__ == 'minicpp']


def stubBases(cls):
    # The bases a stub declares: the module's own, Python's built-in ones (minicpp.Failure
    # is a RuntimeError) and enum's (CDevice is an enum.IntEnum); not pybind11's internal
    # base, nor object.
    bases = []
    for b in cls.__bases__:
        if b.__module__ == 'minicpp' or (b.__module__ == 'builtins' and b is not object):
            bases.append(b.__name__)
        elif b.__module__ == 'enum':
            bases.append('enum.' + b.__name__)
    return bases


def isEnum(cls):
    return issubclass(cls, enum.Enum)


# ---------------------------------------------------------------------------------------- stubs

def pyiType(t):
    return t.replace(MOD, '') if t else t


def pyiDef(name, ov, isMember, indent):
    params = []
    for k, (pname, ptype, default) in enumerate(ov.params):
        if isMember and k == 0:
            params.append('self')
            continue
        p = pname if ptype is None else f'{pname}: {pyiType(ptype)}'
        if default is not None:
            p += ' = ...'
        params.append(p)
    return f'{indent}def {name}({", ".join(params)}) -> {pyiType(ov.ret)}: ...'


def pyiDoc(text, indent):
    if not text:
        return []
    text = text.replace('\\', '\\\\').replace('"""', '\\"\\"\\"')
    lines = text.splitlines()
    if len(lines) == 1:
        return [f'{indent}"""{lines[0]}"""']
    return [f'{indent}"""{lines[0]}'] + [f'{indent}{l}' if l else '' for l in lines[1:]] + [f'{indent}"""']


# Operators whose Python signature differs from object's (they build constraints).
OVERRIDES = {'__eq__', '__ne__'}


def pyiFunction(name, obj, isMember, indent):
    out = []
    ovs = overloads(name, obj.__doc__)
    for ov in ovs:
        if len(ovs) > 1:
            out.append(f'{indent}@typing.overload')
        head = pyiDef(name, ov, isMember, indent)[:-len(' ...')]   # "def f(...) -> R:"
        line = head if ov.prose else head + ' ...'
        if isMember and name in OVERRIDES:
            line += '  # type: ignore[override]'
        out.append(line)
        if ov.prose:
            out.extend(pyiDoc(ov.prose, indent + '    '))
            out.append(f'{indent}    ...')
    return out


def basesFirst(classes):
    """The classes, each after its bases (otherwise in the given order)."""
    done, out = set(), []
    def place(name, cls):
        if name in done:
            return
        for b in ownBases(cls):
            place(b, getattr(minicpp, b))
        done.add(name)
        out.append((name, cls))
    for name, cls in classes:
        place(name, cls)
    return out


def genPyi():
    classes, functions = moduleContents()
    classes = basesFirst(classes)
    out = ['# Generated by bindings/python/gendoc.py from the minicpp module: do not edit.', '"""']
    out += (minicpp.__doc__ or '').replace('\\', '\\\\').splitlines()
    out += ['"""', 'import collections.abc', 'import enum', 'import typing', '']
    for name, cls in classes:
        bases = stubBases(cls)
        out.append(f'class {name}({", ".join(bases)}):' if bases else f'class {name}:')
        out.extend(pyiDoc(cls.__doc__, '    '))
        if isEnum(cls):
            for member in cls:
                out.append(f'    {member.name} = {member.value}')
                out.extend(pyiDoc(member.__doc__, '    '))
            out.append('')
            continue
        for mname, kind, member in members(cls):
            if kind == 'property':
                ret = overloads('', '(' + (member.fget.__doc__ or '').split('(', 1)[-1])
                rtype = pyiType(ret[0].ret) if ret else 'typing.Any'
                out.append('    @property')
                out.append(f'    def {mname}(self) -> {rtype}:')
                out.extend(pyiDoc(member.__doc__, '        '))
                out.append('        ...')
            else:
                out.extend(pyiFunction(mname, member, True, '    '))
        out.append('')
    for name, fn in functions:
        out.extend(pyiFunction(name, fn, False, ''))
    return '\n'.join(out) + '\n'


# ------------------------------------------------------------------------------------ reference

def rstType(t):
    if not t:
        return t
    t = t.replace(MOD, '')
    t = t.replace('collections.abc.', '').replace('typing.SupportsInt', 'int')
    t = t.replace('typing.SupportsFloat', 'float').replace('typing.', '')
    return t


def rstProse(text):
    """Docstring prose (plain text) as reST: inline markup characters escaped, except in
    the literal blocks that follow a line ending with '::'."""
    out, literal, base = [], False, 0
    for line in text.splitlines():
        indent = len(line) - len(line.lstrip())
        if literal and line.strip() and indent <= base:
            literal = False
        if literal or not line.strip():
            out.append(line)
        else:
            out.append(re.sub(r'([\\|*`])', r'\\\1', line))
            if line.rstrip().endswith('::'):
                literal, base = True, indent
    return '\n'.join(out)


def rstSig(name, ov, isMember):
    params = []
    for k, (pname, ptype, default) in enumerate(ov.params):
        if isMember and k == 0:
            continue
        p = pname if ptype is None else f'{pname}: {rstType(ptype)}'
        if default is not None:
            p += f' = {default}'
        params.append(p)
    return f'{name}({", ".join(params)}) -> {rstType(ov.ret)}'


def rstBody(ovs, indent):
    """The prose of the overloads: once if they all say the same, else one paragraph each."""
    proses = [rstProse(ov.prose) for ov in ovs]
    unique = list(dict.fromkeys(p for p in proses if p))
    out = []
    if len(unique) <= 1:
        for line in (unique[0] if unique else '').splitlines():
            out.append(indent + line if line else '')
    else:
        for k, p in enumerate(proses, 1):
            lines = p.splitlines() or ['']
            out.append(f'{indent}**({k})** {lines[0]}')
            out += [indent + l if l else '' for l in lines[1:]]
            out.append('')
    return out


def rstCallable(directive, name, obj, isMember, indent):
    ovs = overloads(name, obj.__doc__)
    sigs = [rstSig(name, ov, isMember) for ov in ovs]
    pad = ' ' * len(f'{indent}.. {directive}:: ')
    out = [f'{indent}.. {directive}:: {sigs[0]}'] + [pad + s for s in sigs[1:]]
    out.append('')
    out += rstBody(ovs, indent + '   ')
    out.append('')
    return out


def summary(text):
    """The first sentence of a docstring, for the summary tables."""
    para = ' '.join(l.strip() for l in (text or '').strip().split('\n\n')[0].splitlines())
    # A sentence ends at a period followed by a capital or by the end of the paragraph,
    # which skips "e.g. x", "C_1 or ... (see" and "label: description".
    m = re.match(r'(.+?\.)(?=\s+[A-Z]|$)', para)
    first = m.group(1) if m else para
    return rstProse(first)


def firstProse(obj, name):
    """The prose that describes a function or a class, for its summary line."""
    if inspect.isclass(obj):
        return obj.__doc__ or ''
    ovs = overloads(name, obj.__doc__)
    return next((ov.prose for ov in ovs if ov.prose), '')


def summaryTable(rows):
    """A two-column table: the linked name, then its first sentence."""
    out = ['.. list-table::', '   :widths: 30 70', '   :class: summary', '']
    for role, name, text in rows:
        out += [f'   * - :py:{role}:`{name}`', f'     - {summary(text)}']
    out.append('')
    return out


def rstClass(name, cls):
    out = []
    init = vars(cls).get('__init__')
    if isEnum(cls):
        bases = stubBases(cls)
        out += [f'.. py:class:: {name}', '', '   Base: ' + ', '.join(f'``{b}``' for b in bases), '']
        out += ['   ' + l if l else '' for l in rstProse(cls.__doc__ or '').splitlines()]
        out.append('')
        for member in cls:
            out += [f'   .. py:attribute:: {member.name}', f'      :value: {member.value}', '',
                    '      ' + rstProse((member.__doc__ or '').strip()), '']
        return out
    if init is not None and isMethod(init):
        ovs = overloads('__init__', init.__doc__)
        sigs = [rstSig(name, ov, True).rsplit(' -> ', 1)[0] for ov in ovs]
        pad = ' ' * len('.. py:class:: ')
        out += [f'.. py:class:: {sigs[0]}'] + [pad + s for s in sigs[1:]]
    else:
        out.append(f'.. py:class:: {name}')
    bases = ownBases(cls)
    if bases:
        out += ['', '   Base: ' + ', '.join(f':py:class:`{b}`' for b in bases)]
    out.append('')
    out += ['   ' + l if l else '' for l in rstProse(cls.__doc__ or '').splitlines()]
    out.append('')
    if init is not None and isMethod(init):
        ovs = overloads('__init__', init.__doc__)
        if any(ov.prose for ov in ovs):
            out += ['   Constructors:', '']
            out += rstBody(ovs, '   ')
            out.append('')
    for mname, kind, member in members(cls):
        if mname.startswith('__'):
            continue   # operators are described in the class's docstring
        if kind == 'property':
            ret = overloads('', '(' + (member.fget.__doc__ or '').split('(', 1)[-1])
            out += [f'   .. py:property:: {mname}']
            if ret:
                out += [f'      :type: {rstType(ret[0].ret)}']
            out += ['', '      ' + rstProse((member.__doc__ or '').strip()), '']
        else:
            out += rstCallable('py:method', mname, member, True, '   ')
    return out


# The pages of the reference: file name, title, one-line description, then its function
# groups (subsection title, function names) and its classes. A function or class not
# listed anywhere lands on the last page.
PAGES = [
    ('solver', 'Solver and variables', 'Create a solver, its variables and arrays of variables.',
     [('Functions', ['makeSolver', 'makeIntVar', 'makeBoolVar', 'intVarArray', 'boolVarArray'])],
     ['CPSolver', 'AVar', 'VarInt', 'VarBool', 'VecIntVar', 'VecBoolVar', 'Failure']),
    ('arithmetic', 'Arithmetic and linear constraints',
     'Equalities, sums and domain restrictions, and the constraint objects they return.',
     [('Functions', ['equal', 'notEqual', 'equalAbsDiff', 'sum', 'inside', 'outside'])],
     ['Constraint', 'ConstraintDesc']),
    ('globals', 'Global constraints',
     'AllDifferent, circuit, tables, automata, knapsack, element, lexicographic order and '
     'constructive disjunction.',
     [('Functions', ['allDifferent', 'allDifferentAC', 'circuit', 'table', 'negTable', 'automaton',
                     'regular', 'knapsack', 'knapsackLPBound', 'lexLeq', 'element', 'elementBC',
                     'elementVar', 'cdisj'])],
     ['Automaton', 'CDisjunction', 'CDisjClause']),
    ('scheduling', 'Scheduling', 'Cumulative resources, on the CPU or the GPU.',
     [('Functions', ['cumulativeER', 'cumulativeTT'])],
     ['CDevice']),
    ('logic', 'Logic and reification', 'Clauses, implications and reified comparisons.',
     [('Functions', ['clause', 'isClause', 'implies', 'isEqual', 'isLess', 'isLessOrEqual',
                     'isLarger', 'isLargerOrEqual'])],
     []),
    ('search', 'Search', 'Branchings, objectives, depth-first search, limits, restarts and LNS.',
     [('Objectives', ['minimize', 'maximize']),
      ('Branchings', ['firstFail', 'smallest', 'firstFailInterchangeable', 'inputOrderIncreasing',
                      'inputOrderDecreasing', 'forall', 'label', 'land', 'indomain_min', 'indomain_max',
                      'indomainUpTo', 'DFFFail']),
      ('Variable selection', ['selectFirst', 'selectFirstUnbound', 'selectFirstFail', 'selectMin',
                              'maxBoundValue']),
      ('Restarts, limits and LNS', ['limitFailures', 'limitTime', 'repeat', 'lns'])],
     ['DFSearch', 'SearchStatistics', 'Branches', 'Objective']),
    ('internals', 'Internals', 'Classes users do not handle directly.',
     [],
     ['Storage', 'Alloci']),
]


def genApi():
    """The reference pages, as {file name: text}: an index, then one page per topic."""
    classes, functions = moduleContents()
    fns = dict(functions)
    byName = dict(classes)
    placedF = {n for page in PAGES for _, names in page[3] for n in names}
    placedC = {n for page in PAGES for n in page[4]}
    pages = [list(p) for p in PAGES]
    pages[-1][3] = pages[-1][3] + [('Other functions', [n for n in fns if n not in placedF])]
    pages[-1][4] = pages[-1][4] + [n for n in byName if n not in placedC]
    head = '.. Generated by bindings/python/gendoc.py from the minicpp module: do not edit.'
    files = {}
    index = [head, '', 'API reference', '=============', '',
             'Everything is in the ``minicpp`` module (``import minicpp as cp``). The reference is',
             'generated from the module itself: the same text shows in ``help()`` and in editors,',
             'through the type stubs ``minicpp.pyi``.', '']
    for fname, title, blurb, groups, clsNames in pages:
        groups = [(g, [n for n in names if n in fns]) for g, names in groups]
        groups = [(g, names) for g, names in groups if names]
        clsNames = [n for n in clsNames if n in byName]
        index += [f':doc:`{title} <{fname}>`', f'   {blurb}', '']
        out = [head, '', title, '=' * len(title), '']
        if fname == pages[0][0]:
            out += ['.. py:module:: minicpp', '']
        else:
            out += ['.. py:currentmodule:: minicpp', '']
        out += [blurb, '']
        rows = [('func', n, firstProse(fns[n], n)) for _, names in groups for n in names]
        rows += [('class', n, byName[n].__doc__) for n in clsNames]
        out += summaryTable(rows)
        for g, names in groups:
            out += [g, '-' * len(g), '']
            for n in names:
                out += rstCallable('py:function', n, fns[n], False, '')
        if clsNames:
            out += ['Classes', '-------', '']
            for n in clsNames:
                out += rstClass(n, byName[n])
        files[fname + '.rst'] = '\n'.join(out) + '\n'
    index += ['.. toctree::', '   :hidden:', '']
    index += [f'   {p[0]}' for p in pages]
    files['index.rst'] = '\n'.join(index) + '\n'
    return files


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--pyi', help='write the type stubs there')
    ap.add_argument('--api-dir', help='write the API reference pages (index.rst, ...) in that directory')
    a = ap.parse_args()
    if not (a.pyi or a.api_dir):
        ap.error('give --pyi and/or --api-dir')
    if a.pyi:
        with open(a.pyi, 'w') as f:
            f.write(genPyi())
    if a.api_dir:
        os.makedirs(a.api_dir, exist_ok=True)
        for fname, text in genApi().items():
            with open(os.path.join(a.api_dir, fname), 'w') as f:
                f.write(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
