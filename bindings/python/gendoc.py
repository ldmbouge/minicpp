#!/usr/bin/env python3
# Generate, from the minicpp module itself (the signatures and docstrings pybind11 embeds):
#   --pyi FILE   type stubs (minicpp.pyi), for editors and type checkers;
#   --rst FILE   the API reference page of the Sphinx documentation (docs/python).
# No third-party package is needed. Run with the module on PYTHONPATH:
#   PYTHONPATH=build/bindings/python python3 bindings/python/gendoc.py --pyi minicpp.pyi
import argparse
import inspect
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
    out += ['"""', 'import collections.abc', 'import typing', '']
    for name, cls in classes:
        bases = ownBases(cls)
        out.append(f'class {name}({", ".join(bases)}):' if bases else f'class {name}:')
        out.extend(pyiDoc(cls.__doc__, '    '))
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


# Sections of the reference, by function name; anything not listed lands in "Other".
SECTIONS = [
    ('Solver and variables', ['makeSolver', 'makeIntVar', 'makeBoolVar', 'intVarArray', 'boolVarArray']),
    ('Arithmetic and linear constraints', ['equal', 'notEqual', 'equalAbsDiff', 'sum', 'inside', 'outside']),
    ('Global constraints', ['allDifferent', 'allDifferentAC', 'circuit', 'table', 'negTable', 'automaton',
                            'regular', 'knapsack', 'knapsackLPBound', 'lexLeq', 'element', 'elementBC',
                            'elementVar', 'cdisj']),
    ('Logic and reification', ['clause', 'isClause', 'implies', 'isEqual', 'isLess', 'isLessOrEqual',
                               'isLarger', 'isLargerOrEqual']),
    ('Objectives', ['minimize', 'maximize']),
    ('Branchings', ['firstFail', 'firstFailInterchangeable', 'inputOrderIncreasing', 'inputOrderDecreasing',
                    'forall', 'label', 'land', 'indomain_min', 'indomain_max', 'indomainUpTo', 'DFFFail']),
    ('Restarts, limits and LNS', ['limitFailures', 'limitTime', 'repeat', 'lns']),
    ('Variable selection', ['selectFirst', 'selectFirstUnbound', 'selectFirstFail', 'selectMin',
                            'maxBoundValue']),
]
# Classes users meet first come first; internal ones last.
CLASS_ORDER = ['CPSolver', 'VarInt', 'VarBool', 'VecIntVar', 'VecBoolVar', 'Constraint', 'ConstraintDesc',
               'Objective', 'DFSearch', 'SearchStatistics', 'Branches', 'CDisjunction', 'CDisjClause',
               'Automaton', 'AVar', 'Storage', 'Alloci']


def genRst():
    classes, functions = moduleContents()
    fns = dict(functions)
    out = ['.. Generated by bindings/python/gendoc.py from the minicpp module: do not edit.', '',
           'API reference', '=============', '', '.. py:module:: minicpp', '', 'Functions', '---------', '']
    placed = set()
    for title, names in SECTIONS:
        out += [title, '~' * len(title), '']
        for n in names:
            if n in fns:
                out += rstCallable('py:function', n, fns[n], False, '')
                placed.add(n)
    rest = [n for n in fns if n not in placed]
    if rest:
        out += ['Other', '~~~~~', '']
        for n in rest:
            out += rstCallable('py:function', n, fns[n], False, '')
    out += ['Classes', '-------', '']
    byName = dict(classes)
    order = [n for n in CLASS_ORDER if n in byName] + [n for n in byName if n not in CLASS_ORDER]
    for name in order:
        cls = byName[name]
        init = vars(cls).get('__init__')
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
    return '\n'.join(out) + '\n'


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--pyi', help='write the type stubs there')
    ap.add_argument('--rst', help='write the API reference there')
    a = ap.parse_args()
    if not (a.pyi or a.rst):
        ap.error('give --pyi and/or --rst')
    if a.pyi:
        with open(a.pyi, 'w') as f:
            f.write(genPyi())
    if a.rst:
        with open(a.rst, 'w') as f:
            f.write(genRst())
    return 0


if __name__ == '__main__':
    sys.exit(main())
