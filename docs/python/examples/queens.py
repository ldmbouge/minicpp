# The n-queens problem: place n queens on an n x n board, none attacking another.
# q[i] is the row of the queen in column i.
import sys
import minicpp

n = 8
cp = minicpp.makeSolver()
q = minicpp.intVarArray(cp, n, n)                        # n variables, domain 0..n-1
cp.post(minicpp.allDifferent(q))                         # one queen per row
cp.post(minicpp.allDifferent([q[i] + i for i in range(n)]))   # one per diagonal
cp.post(minicpp.allDifferent([q[i] - i for i in range(n)]))   # one per anti-diagonal

search = minicpp.DFSearch(cp, minicpp.firstFail(cp, q))
solutions = []
search.onSolution(lambda: solutions.append([x.min for x in q]))
stats = search.solve()

print("first solution:", solutions[0])
print("solutions:", stats.numberOfSolutions(), "nodes:", stats.numberOfNodes())
sys.exit(0 if len(solutions) == 92 else 1)
