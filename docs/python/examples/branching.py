# A branching written in Python: first-fail on the queens, as firstFail does in C++.
import sys
import minicpp

n = 8
cp = minicpp.makeSolver()
q = minicpp.intVarArray(cp, n, n)
cp.post(minicpp.allDifferent(q))
cp.post(minicpp.allDifferent([q[i] + i for i in range(n)]))
cp.post(minicpp.allDifferent([q[i] - i for i in range(n)]))

def firstFail():
    free = [x for x in q if not x.isBound]
    if not free:
        return minicpp.Branches()                       # no decision left: a solution
    x = min(free, key=lambda v: v.size)
    v = x.min
    return minicpp.Branches(lambda: cp.post(x == v),    # left: x == v
                            lambda: cp.post(x != v))    # right, on backtrack: x != v

python = minicpp.DFSearch(cp, firstFail).solve()
builtin = minicpp.DFSearch(cp, minicpp.firstFail(cp, q)).solve()
print("Python  :", python.numberOfSolutions(), "solutions,", python.numberOfNodes(), "nodes")
print("built-in:", builtin.numberOfSolutions(), "solutions,", builtin.numberOfNodes(), "nodes")
sys.exit(0 if (python.numberOfSolutions(), python.numberOfNodes()) ==
         (builtin.numberOfSolutions(), builtin.numberOfNodes()) else 1)
