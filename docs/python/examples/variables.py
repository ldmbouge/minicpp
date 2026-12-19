# Creating variables: one at a time, as arrays, or in Python lists.
import minicpp

cp = minicpp.makeSolver()

# One variable: an integer with domain lo..hi, or a Boolean.
x = minicpp.makeIntVar(cp, 0, 2)
b = minicpp.makeBoolVar(cp)

# n variables sharing a domain: a VecIntVar (a VecBoolVar for Booleans).
d = minicpp.intVarArray(cp, 3, 1, 3)              # domain 1..3
q = minicpp.intVarArray(cp, 3, 4)                 # domain 0..3 (n variables, 4 values)
flags = minicpp.boolVarArray(cp, 3, True)
first, second, third = d                          # unpacks, iterates and indexes like a list

# Variables with different domains: a Python list.
ys = [minicpp.makeIntVar(cp, 0, k) for k in range(3)]   # domains 0..0, 0..1, 0..2

cp.post(minicpp.allDifferent(d))
cp.post(minicpp.allDifferent(ys))                 # a list works wherever a VecIntVar does
cp.post(first >= 3)
print("d: ", d)
print("ys:", ys)

e = d[x]                                          # a variable index: e == d[x], posted at once
print("d[x]:", e)

zs = minicpp.intVarArray(cp, ys)                  # list -> VecIntVar, the same variables
print("zs[-1] is ys[2]:", zs[-1] is ys[2], "; list(d)[1:]:", list(d)[1:])
try:
    d[3]
except IndexError as err:
    print("d[3] raised IndexError:", err)
