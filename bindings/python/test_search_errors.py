#!/usr/bin/env python3
# Failures versus errors in a search driven from Python:
#  - a solver failure raised in Python code (minicpp.Failure, a RuntimeError, from
#    cp.post in an alternative) fails the node, exactly as a failure in C++ does, also
#    inside a scoped limit (limitFailures);
#  - any other exception (a NameError, say) raised in a branching, an alternative, a
#    solution listener or LNS's freeze stops the search and reaches the caller of
#    solve/optimize with its own type; the domains are back at the root, and the same
#    model can be searched again.
import sys
import minicpp as m

problems = []


def check(cond, what):
    if not cond:
        problems.append(what)


def queens(n):
    cp = m.makeSolver()
    q = m.intVarArray(cp, n, n)
    for i in range(n):
        for j in range(i + 1, n):
            cp.post(q[i] != q[j])
            cp.post(q[i] != q[j] + (j - i))
            cp.post(q[i] != q[j] - (j - i))
    return cp, q


def pyFirstFail(cp, q):
    """First fail written in Python: the same tree as minicpp.firstFail."""
    def branching():
        x = m.selectMin(q, lambda v: v.size > 1, lambda v: v.size)
        if x is None:
            return m.Branches()
        v = x.min
        return m.Branches(lambda: cp.post(x == v), lambda: cp.post(x != v))
    return branching


def stats(s):
    return (s.numberOfSolutions(), s.numberOfFailures(), s.numberOfNodes())


def atRoot(q, n):
    return all(x.size == n for x in q)


def raises(kind, f):
    try:
        f()
    except kind:
        return True
    return False


# minicpp.Failure is a RuntimeError, raised by a failing post.
check(issubclass(m.Failure, RuntimeError), "Failure is not a RuntimeError")
cp, q = queens(4)
check(raises(m.Failure, lambda: cp.post(q[0] == 9)), "a failing post does not raise Failure")

# Failures raised in Python alternatives count as failures: same tree as in C++.
cp, q = queens(6)
inCpp = stats(m.DFSearch(cp, m.firstFail(cp, q)).solve())
cp, q = queens(6)
inPython = stats(m.DFSearch(cp, pyFirstFail(cp, q)).solve())
check(inCpp == (4, inCpp[1], inCpp[2]), "6-queens: not 4 solutions")
check(inCpp == inPython, "Python failures counted differently: %s vs %s" % (inCpp, inPython))

# ... also by a scoped limit.
for limit in (3, 10, 25):
    cp, q = queens(8)
    a = stats(m.DFSearch(cp, m.limitFailures(cp, limit, m.firstFail(cp, q))).solve())
    cp, q = queens(8)
    b = stats(m.DFSearch(cp, m.limitFailures(cp, limit, pyFirstFail(cp, q))).solve())
    check(a == b, "limitFailures(%d): %s in C++, %s from Python" % (limit, a, b))

# A NameError in a branching stops the search and reaches Python.
cp, q = queens(6)
calls = [0]
ff = m.firstFail(cp, q)


def faultyBranching():
    calls[0] += 1
    if calls[0] == 5:
        undefinedName  # noqa: F821
    return ff()


check(raises(NameError, lambda: m.DFSearch(cp, faultyBranching).solve()),
      "NameError in a branching did not reach Python")
check(atRoot(q, 6), "domains not restored after an error in a branching")
check(stats(m.DFSearch(cp, m.firstFail(cp, q)).solve()) == inCpp,
      "the model does not solve as before after an error in a branching")

# ... in an alternative.
cp, q = queens(6)
tries = [0]


def faultyAlternatives():
    x = m.selectMin(q, lambda v: v.size > 1, lambda v: v.size)
    if x is None:
        return m.Branches()
    v = x.min

    def left():
        tries[0] += 1
        if tries[0] == 4:
            raise KeyError("boom")
        cp.post(x == v)
    return m.Branches(left, lambda: cp.post(x != v))


check(raises(KeyError, lambda: m.DFSearch(cp, faultyAlternatives).solve()),
      "KeyError in an alternative did not reach Python")
check(atRoot(q, 6), "domains not restored after an error in an alternative")

# ... in a solution listener.
cp, q = queens(6)
search = m.DFSearch(cp, m.firstFail(cp, q))
seen = [0]


def faultyListener():
    seen[0] += 1
    if seen[0] == 2:
        undefinedName  # noqa: F821


search.onSolution(faultyListener)
check(raises(NameError, search.solve), "NameError in onSolution did not reach Python")
check(seen[0] == 2, "the search went on after the error in onSolution")
check(atRoot(q, 6), "domains not restored after an error in onSolution")
check(stats(m.DFSearch(cp, m.firstFail(cp, q)).solve()) == inCpp,
      "the model does not solve as before after an error in onSolution")

# ... in LNS's freeze, under optimize.
cp, q = queens(8)
obj = m.minimize(q[0])
best = [0] * 8
freezes = [0]


def capture():
    for i in range(8):
        best[i] = q[i].min


def faultyFreeze():
    freezes[0] += 1
    if freezes[0] == 3:
        undefinedName  # noqa: F821
    cp.post(q[1] == best[1])   # may fail: a failure only starts the next iteration


# The iteration limit leaves room for a first solution: until there is one, freeze is
# not called and every iteration repeats the same search.
lnsSearch = m.DFSearch(cp, m.lns(cp, capture, faultyFreeze, m.firstFail(cp, q),
                                 lambda s: s.numberOfFailures() >= 100))
check(raises(NameError, lambda: lnsSearch.optimize(obj, lambda s: freezes[0] >= 10)),
      "NameError in freeze did not reach Python")
check(freezes[0] == 3, "the lns went on after the error in freeze")
check(atRoot(q, 8), "domains not restored after an error in freeze")

for p in problems:
    print("FAIL:", p)
print("%d problem(s)" % len(problems))
sys.exit(1 if problems else 0)
