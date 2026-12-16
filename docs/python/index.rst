minicpp for Python
==================

minicpp is a constraint programming solver written in C++. The ``minicpp`` Python module
exposes it: you state a model with variables and constraints in Python, and the
propagation and search run in C++.

.. literalinclude:: examples/queens.py
   :caption: The 8 queens (docs/python/examples/queens.py)

Output::

    first solution: [0, 4, 7, 5, 2, 6, 1, 3]
    solutions: 92 nodes: 383

.. toctree::
   :maxdepth: 2

   guide
   api/index

Building
--------

The module is built with the rest of minicpp, by CMake (``BUILD_PYTHON_BINDINGS``,
``ON`` by default):

.. code-block:: bash

    cmake -S . -B build
    cmake --build build --target minicpp
    export PYTHONPATH=$PWD/build/bindings/python

The build also writes ``minicpp.pyi`` next to the module: type stubs carrying every
signature and docstring, which editors (VS Code, PyCharm) and type checkers use for
completion and checking. ``help(minicpp)`` and ``help(minicpp.knapsack)`` show the same
documentation in the interpreter.

This site is built by ``cmake --build build --target python-docs`` (Sphinx needed), into
``build/docs/python/html``. The C++ library has its own reference, built by Doxygen
(target ``docs``), which details the algorithms behind each constraint.
