# Failure and immediate pruning.
import minicpp

cp = minicpp.makeSolver()
x = minicpp.makeIntVar(cp, 0, 9)
y = minicpp.makeIntVar(cp, 0, 9)
cp.post(y == x + 1)                     # a Constraint (x + 1 is a view), posted
print("after y == x + 1:", x, y)

cp.post(x <= 5)                         # x <= 5 prunes x as it is evaluated; post gets None
print("after x <= 5:    ", x, y)

c = (x == 3)                            # a ConstraintDesc: nothing happens yet
print("x == 3 is a", type(c).__name__, "; x is still", x)
cp.post(c)
print("after posting it:", x, y)

try:
    cp.post(y != 4)                     # y is 4: no solution
except minicpp.Failure as e:             # a RuntimeError: except RuntimeError works too
    print("posting y != 4 raised Failure:", e)
