# m = max(x, y), stated as x <= m, y <= m and the constructive disjunction
# (m == x) or (m == y).
import sys
import minicpp

cp = minicpp.makeSolver()
x = minicpp.makeIntVar(cp, 5, 10)
y = minicpp.makeIntVar(cp, 4, 11)
m = minicpp.makeIntVar(cp, 0, 20)
cp.post(x <= m)
cp.post(y <= m)
print("without the disjunction:", m)

cd = minicpp.cdisj(cp)
cd.clause(lambda c: c.post(c[m] == c[x]))      # c[v] is the clause's own copy of v
cd.clause(lambda c: c.post(c[m] == c[y]))
cp.post(cd)
print("with it:                ", m)
sys.exit(0 if (m.min, m.max) == (5, 11) else 1)
