#!/usr/bin/python3
# n-queens (n = 12, all solutions), searched with firstFail: the unbound variable with
# the smallest domain (first on ties), then x == min(x), else x != min(x). The branching
# runs in C++. nqueensCustom.py writes the same branching in Python, to show how.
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

search = minicpp.DFSearch(cp, minicpp.firstFail(cp, q))
search.onSolution(lambda: print([q[i].min for i in range(0, n)]))
stat = search.solve()
print(stat)
