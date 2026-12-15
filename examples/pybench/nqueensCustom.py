#!/usr/bin/python3
# n-queens (n = 12, all solutions) with a branching written in Python, to show how:
# a branching is any function of no arguments returning Branches, the alternatives
# to try at the current node, left to right; empty Branches means "no decision left"
# (a solution). Each alternative is a function that posts a constraint.
#
# This one is first-fail: the unbound variable with the smallest domain (first on
# ties), then x == min(x), else x != min(x). It explores the same tree as
# firstFail(cp, q), used by nqueens.py (116081 nodes, 14200 solutions), but every
# node calls back into Python, scans q in Python and creates two Python closures:
# about 9.7 s, against 0.46 s for nqueens.py. Write the branching by hand only when
# no combinator (firstFail, forall, label, land, ...) expresses it.
import minicpp

n = 12
cp = minicpp.makeSolver()
q = minicpp.intVarArray(cp, n, 1, n)

for i in range(0, n):
    for j in range(i + 1, n):
        cp.post(q[i] != q[j])
        cp.post(q[i] != q[j] + i - j)
        cp.post(q[i] != q[j] + j - i)

print("Starting search...")


def firstFailBranching():
    x = minicpp.selectMin(q, lambda v: v.size > 1, lambda v: v.size)
    if x is None:
        return minicpp.Branches()
    c = x.min
    return minicpp.Branches(lambda: cp.post(x == c),
                            lambda: cp.post(x != c))


search = minicpp.DFSearch(cp, firstFailBranching)
search.onSolution(lambda: print([q[i].min for i in range(0, n)]))
stat = search.solve()
print(stat)
