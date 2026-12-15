#!/usr/bin/python3
# Port of objcp's Clo/cdisj/main.m (and of examples/basic/cdisj.cpp): m = max(x,y) as
#    x <= m, y <= m, (m == x) \/ (m == y)     (a constructive disjunction)
# with x in 5..10, y in 4..11, m in 0..20. The disjunction narrows m to 5..11 at the root
# (the inequalities alone give 5..20). Labels x, then y, then m, and checks every solution.
import sys
import minicpp

cp = minicpp.makeSolver()
x = minicpp.makeIntVar(cp, 5, 10)
y = minicpp.makeIntVar(cp, 4, 11)
m = minicpp.makeIntVar(cp, 0, 20)
cp.post(x <= m)
cp.post(y <= m)

cd = minicpp.cdisj(cp)
cd.clause(lambda c: c.post(c[m] == c[x]))   # c[v]: the clause's own copy of v
cd.clause(lambda c: c.post(c[m] == c[y]))
cp.post(cd)
print("root: x =", x, ", y =", y, ", m =", m)

order = [x, y, m]
def label():                                  # first unbound in order, smallest value first
    for v in order:
        if not v.isBound:
            a = v.min
            return minicpp.Branches(lambda: cp.post(v == a), lambda: cp.post(v != a))
    return minicpp.Branches()

sols = []
search = minicpp.DFSearch(cp, label)
search.onSolution(lambda: sols.append((x.min, y.min, m.min)))
stat = search.solve()
for s in sols:
    print(*s)
print("#sol =", len(sols))
print(stat)
ok = len(sols) == 6 * 8 and len(set(sols)) == len(sols) and all(c == max(a, b) for a, b, c in sols)
print("Check:", "passed" if ok else "FAILED")
sys.exit(0 if ok else 1)
