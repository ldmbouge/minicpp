#!/usr/bin/python3
# Port of examples/basic/knapsackOpt.cpp (itself a port of objcp's Clo/knapsackOpt/main.m):
# multi-dimensional 0/1 knapsack (OR-Library mknap1, in data/knapsack), maximizing the profit.
# Model: x[j] in {0,1}; for every dimension i, knapsack(x, r[i], c[i]) with c[i] in 0..b[i];
# maximize sum_j p[j] * x[j].
# Option lp (not in objcp): also post, per dimension, knapsackLPBound, the Dantzig (LP)
# bound of that row on the profit, with fixing.
# Search: forall x[j] unbound, ordered by domain size, label x[j]; down (x == 0 first)
# or up (x == 1 first); branch and bound. Every solution is checked, and the best against the
# file's optimum.
#
# Usage:
#   knapsackOpt.py [instance 0..5 (2)] [search 0: down first, 1: up first (0)] [lp 0|1 (0)] [data dir]
import os
import sys
import minicpp

FILES = ["mknap1-0.txt", "mknap1-2.txt", "mknap1-3.txt", "mknap1-4.txt", "mknap1-5.txt", "mknap1-6.txt"]

which = int(sys.argv[1]) if len(sys.argv) > 1 else 2
up = int(sys.argv[2]) if len(sys.argv) > 2 else 0
lp = int(sys.argv[3]) if len(sys.argv) > 3 else 0
data = sys.argv[4] if len(sys.argv) > 4 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "data", "knapsack")
if not (0 <= which < len(FILES)) or up not in (0, 1) or lp not in (0, 1):
    print("usage: knapsackOpt.py [instance 0..5] [search 0|1] [lp 0|1] [data dir]", file=sys.stderr)
    sys.exit(2)

with open(os.path.join(data, FILES[which])) as f:
    tok = [int(t) for t in f.read().split()]
n, m, opt = tok[0], tok[1], tok[2]
pos = 3
p = tok[pos:pos + n]
pos += n
r = []
for i in range(m):
    r.append(tok[pos:pos + n])
    pos += n
b = tok[pos:pos + m]
print(f"Instance {FILES[which]}: {n} items, {m} dimensions, optimum {opt}, search "
      f"{'up' if up else 'down'} first{', LP bounds' if lp else ''}")

cp = minicpp.makeSolver()
x = minicpp.intVarArray(cp, n, 0, 1)
for i in range(m):
    cp.post(minicpp.knapsack(x, r[i], minicpp.makeIntVar(cp, 0, b[i])))
obj = minicpp.sum(x, p)
if lp:
    for i in range(m):
        cp.post(minicpp.knapsackLPBound(x, p, r[i], b[i], obj))

# forall j suchThat x[j] unbound orderedBy |D(x[j])|: label x[j], trying the smallest
# value first (down) or the largest (up).
sign = -1 if up else 1
label = minicpp.forall(cp, range(n),
                       lambda j: not x[j].isBound,
                       lambda j: x[j].size,
                       lambda j: minicpp.label(cp, x[j], lambda v: sign * v))

nbErrors = 0
best = -1
def onSolution():
    global nbErrors, best
    sol = [v.min for v in x]
    tot = sum(pj * xj for pj, xj in zip(p, sol))
    ok = tot == obj.min and all(sum(w * xj for w, xj in zip(r[i], sol)) <= b[i] for i in range(m))
    nbErrors += not ok
    best = tot
    print(f"Solution: profit {tot}" + ("" if ok else "  Check: FAILED"))

search = minicpp.DFSearch(cp, label)
search.onSolution(onSolution)
stat = search.optimize(minicpp.maximize(obj))
optimal = best == opt
print(f"Best: {best} {'==' if optimal else '!='} {opt} (known optimum)")
print("Check:", "passed" if nbErrors == 0 and optimal else "FAILED")
print(stat)
sys.exit(0 if nbErrors == 0 and optimal else 1)
