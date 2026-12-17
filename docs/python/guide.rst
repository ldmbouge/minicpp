Guide
=====

Every example on this page is a script in ``docs/python/examples``, run by the test
suite (``ctest -R testPythonGuide``), so what you read here works.

A first model
-------------

A model is a solver, its variables, and the constraints posted on it:

- ``makeSolver()`` creates the solver.
- ``makeIntVar(cp, lo, hi)`` creates a variable with domain ``lo..hi``; ``intVarArray(cp,
  n, lo, hi)`` creates ``n`` of them (``intVarArray(cp, n, k)``: domain ``0..k-1``).
- Constraint functions (`allDifferent`, `table`, `knapsack`, ...) return a
  `Constraint`; ``cp.post(c)`` adds it and propagates.
- A `DFSearch` explores the model depth first, guided by a branching.

The queens on the :doc:`front page <index>` follow that outline. Wherever a function takes
variables, a Python list works as well as the `VecIntVar` from `intVarArray`: there,
``[q[i] + i for i in range(n)]`` is a list of views, variables standing for ``q[i] + i``
without any constraint.

Variables and arrays of variables
---------------------------------

There are three ways to create variables, depending on how many there are and whether
they share a domain:

- ``makeIntVar(cp, lo, hi)`` creates one integer variable with domain ``lo..hi``, and
  ``makeBoolVar(cp)`` one Boolean variable.
- ``intVarArray(cp, n, lo, hi)`` creates ``n`` variables with the same domain ``lo..hi``,
  as a `VecIntVar`; ``intVarArray(cp, n, k)`` is short for domain ``0..k-1``.
  ``boolVarArray(cp, n, True)`` does the same for Booleans, as a `VecBoolVar`. Use them
  whenever the variables share a domain.
- A Python list, built by a comprehension, when the domains differ:
  ``[makeIntVar(cp, 0, k) for k in range(n)]``. A list also gathers views and
  expressions, such as ``[q[i] + i for i in range(n)]`` in the queens.

Every function that takes variables accepts a `VecIntVar` or a list alike. A `VecIntVar`
supports ``len``, iteration, unpacking (``a, b, c = xs``), ``xs[i]`` and ``xs[i] = x``,
with negative indexes counting from the end; an index out of range raises
``IndexError``. It also supports ``xs[y]`` with a variable ``y``: a fresh variable equal
to the ``y``-th entry (an element constraint, posted at once). With a list, declare that
variable ``z`` yourself and post ``elementVar(xs, y, z)``.

Both convert into each other in one call, sharing the same variables: ``list(xs)`` gives
a Python list (for slicing, say), and ``intVarArray(cp, ys)`` gives a `VecIntVar` holding
the variables of the list ``ys`` (``boolVarArray(cp, bs)`` for Booleans).

`VecIntVar` exists for the element constraint: a Python list cannot be indexed with a
variable, a `VecIntVar` can, so ``xs[y]`` reads as it does on paper. It also lives in
the solver's own memory (an array created during search is reclaimed when the search
backtracks), and functions receive it as it is, whereas a list is copied into a C++
array at every call that takes it.

.. literalinclude:: examples/variables.py

Output::

    d:  [x_2(3), x_3((2)[1..2]), x_4((2)[1..2])]
    ys: [x_11(0), x_12(1), x_13(2)]
    d[x]: x_14((3)[1..3])
    zs[-1] is ys[2]: True ; list(d)[1:]: [x_3((2)[1..2]), x_4((2)[1..2])]
    d[3] raised IndexError: index 3 out of range for an array of 3

The domains of ``ys`` show propagation at work: ``ys[0]`` can only be 0, so
`allDifferent` removes 0 from ``ys[1]``, which leaves 1, and so on.

Posting, pruning and failure
----------------------------

Comparisons between variables (``x == y``, ``x <= y``) build constraints to post, like the
constraint functions. Comparisons with a constant come in two kinds:

- ``x <= c`` and ``x >= c`` prune ``x`` as soon as they are evaluated and return ``None``.
  Post them anyway (``cp.post(None)`` does nothing): ``cp.post(x >= 1)`` states that
  the bound is a requirement of the model, like every other constraint;
- ``x == c`` and ``x != c`` return a `ConstraintDesc`, which acts once posted.

When propagation proves that there is no solution, the call that triggered it raises
`Failure` (a ``RuntimeError`` whose message is ``FAIL``). At the root, while modeling, that
means the model is infeasible. Inside a search the same failure is a failed node: the
search backtracks and restores the domains, so branchings and callbacks can post
constraints that fail. Any other exception raised in a branching or a callback (a
``NameError``, say) is an error, not a failure: it stops the search, which restores the
domains, and reaches the caller of ``solve`` or ``optimize``.

.. literalinclude:: examples/failure.py

Output::

    after y == x + 1: x_0((9)[0..8]) x_1((9)[1..9])
    after x <= 5:     x_0((6)[0..5]) x_1((6)[1..6])
    x == 3 is a ConstraintDesc ; x is still x_0((6)[0..5])
    after posting it: x_0(3) x_1(4)
    posting y != 4 raised Failure: FAIL

A variable prints as its name, then its domain: ``x_0((6)[0..5])`` has 6 values, 0 to 5.

Arithmetic
----------

``x + c``, ``x - c``, ``x * c`` and ``-x`` are views. Functions that return a *fresh
variable* post the constraint defining it right away, and can therefore raise ``FAIL``:
``sum(xs)``, the weighted ``sum(xs, coefs)``, ``element(array, y)``, and the reifications
(``isEqual(x, c)`` and the like return a `VarBool`).

.. literalinclude:: examples/sendmore.py

Output::

      9567
    + 1085
    = 10652   (1 solution)

Searching
---------

A branching is a function of no arguments that returns the `Branches` of the current
node: the alternatives to try, in order. Empty `Branches` means that no decision is left:
the node is a solution. The built-in branchings run in C++:

- `firstFail`: the unbound variable with the smallest domain, ``x == x.min`` then
  ``x != x.min``;
- `inputOrderIncreasing`, `inputOrderDecreasing`: the first unbound variable;
- `forall`: the loop of a search, with a filter and an order, whose body is usually
  `label`;
- `land`: one branching after another.

`DFSearch.solve` returns the `SearchStatistics`; ``search.onSolution(f)`` calls ``f()`` at
each solution, where every variable is bound (read it with ``x.min``). A limit is a function
of the statistics: ``search.solve(lambda s: s.numberOfSolutions() >= 1)`` stops at the
first solution.

Optimizing
----------

``search.optimize(maximize(x))`` (or `minimize`) runs branch and bound: after each
solution, the next ones must be better. The last solution reported is the optimum when
``stats.getCompleted()`` is true. This knapsack also uses `forall` to take items by
decreasing profit/weight ratio, trying ``x[j] == 1`` first:

.. literalinclude:: examples/knapsack.py

Output::

    profit 71 items [0, 1, 2, 6, 7]
    profit 75 items [0, 1, 3, 6]
    optimal: True  nodes: 6

`knapsackLPBound` is redundant: the model is correct without it, but it bounds the profit
by the linear relaxation of the weight constraint, and fixes the items that cannot reach the
best profit found so far.

Branchings in Python
--------------------

Any Python function returning `Branches` is a branching. Each alternative is a function
of no arguments, typically posting one constraint:

.. literalinclude:: examples/branching.py

Output::

    Python  : 92 solutions, 383 nodes
    built-in: 92 solutions, 383 nodes

The trees are the same, but the Python branching calls back into Python at every node and
scans every variable: prefer the built-in branchings, and `forall` with `label` for a custom
order, whose filter and order functions are the only Python calls.

Constructive disjunction
------------------------

`cdisj` states a disjunction C\ :sub:`1` or C\ :sub:`2` or ... and still prunes: each
clause is propagated on its own copies of the variables, and a variable keeps only the values
that some live clause allows. In a clause, ``c[v]`` is the clause's copy of ``v``:

.. literalinclude:: examples/cdisj.py

Output::

    without the disjunction: x_2((16)[5..20])
    with it:                 x_2((7)[5..11])

Restarts and large neighbourhood search
---------------------------------------

`lns` turns a branching into a large neighbourhood search. ``capture()`` records each
solution; from the second iteration on, ``freeze()`` fixes part of the last one, and the
branching completes the rest, under the iteration limit. A failure in ``freeze`` only
skips that iteration. The search stops by its own limit:

.. literalinclude:: examples/lns.py

Output::

    first: 661  best: 575  improvements: 14  iterations: 200

`repeat` restarts a branching from the same node, and `limitFailures` and `limitTime`
bound each run.
