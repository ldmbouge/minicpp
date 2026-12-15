#!/usr/bin/env python3
# Documentation coverage of the minicpp Python module (run by ctest as testPythonDocs).
#
# Fails, listing every offender, when
#  - a public module function, a class, or a public method or property of a class has
#    no prose (pybind11 always generates signatures; this asks for text besides them),
#    every overload of an overloaded function or method included, constructors too;
#  - any signature, dunder methods included, still shows a pybind11 placeholder
#    argument name (arg0, arg1, ...): every argument must be named with py::arg.
#
# Usage: test_docs.py   (with the minicpp module on PYTHONPATH)
import inspect
import re
import sys

import minicpp

PLACEHOLDER = re.compile(r'\barg\d+\b')


def overloads(name, doc):
    """Split a pybind11 docstring into (signature, prose) pairs, one per overload."""
    lines = (doc or '').splitlines()
    sig = re.compile(r'^(?:\d+\. )?' + re.escape(name) + r'\(')
    blocks = []
    for line in lines:
        s = line.strip()
        if sig.match(s):
            blocks.append([s, []])
        elif blocks and s and s != 'Overloaded function.':
            blocks[-1][1].append(s)
    # An overloaded function starts with a generic "name(*args, **kwargs)" line, not an overload.
    if len(blocks) > 1 and blocks[0][0].startswith(name + '(*args, **kwargs)'):
        blocks = blocks[1:]
    return blocks


def checkCallable(where, name, fn, needProse, problems):
    blocks = overloads(name, fn.__doc__)
    if not blocks:
        problems.append(f'{where}: no signature found in its docstring')
        return
    for sig, prose in blocks:
        if PLACEHOLDER.search(sig):
            problems.append(f'{where}: unnamed argument in {sig}')
        if needProse and not prose:
            problems.append(f'{where}: no description for {sig}')


def main():
    problems = []
    if not (minicpp.__doc__ or '').strip():
        problems.append('module: no docstring')
    for name in sorted(n for n in dir(minicpp) if not n.startswith('_')):
        obj = getattr(minicpp, name)
        if inspect.isclass(obj):
            if not (obj.__doc__ or '').strip():
                problems.append(f'class {name}: no docstring')
            for attr, member in vars(obj).items():
                if attr.startswith('_') and not attr.startswith('__'):
                    continue   # private, e.g. pybind11's own _pybind11_conduit_v1_
                where = f'{name}.{attr}'
                if isinstance(member, property):
                    if not attr.startswith('_') and not (member.__doc__ or '').strip():
                        problems.append(f'{where}: property without docstring')
                elif callable(member) and hasattr(member, '__doc__') and type(member).__name__ == 'instancemethod':
                    dunder = attr.startswith('__')
                    # Dunders: names only (their meaning is the operator's), except constructors.
                    checkCallable(where, attr, member, not dunder or attr == '__init__', problems)
        elif callable(obj):
            checkCallable(name, name, obj, True, problems)
    for p in problems:
        print(p)
    print(f'{len(problems)} documentation problem(s)')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
