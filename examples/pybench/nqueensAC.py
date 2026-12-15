#!/usr/bin/env python3
# Port of examples/basic/nqueensAC.cpp: n-queens with three AC all-different.
from minicpp import *

n = 8
cp = makeSolver()
q = intVarArray(cp, n, 1, n)
cp.post(allDifferentAC([q[i] for i in range(n)]))
cp.post(allDifferentAC([q[i] + i for i in range(n)]))
cp.post(allDifferentAC([q[i] - i for i in range(n)]))

# firstFail: the unbound variable with the smallest domain (first on ties), x == min | x != min.
branch = firstFail(cp, q)

search = DFSearch(cp, branch)
stat = search.solve()
print(stat)
