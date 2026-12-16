# SEND + MORE = MONEY: distinct digits, no leading zero.
import sys
import minicpp

cp = minicpp.makeSolver()
S, E, N, D, M, O, R, Y = letters = [minicpp.makeIntVar(cp, 0, 9) for _ in range(8)]
cp.post(minicpp.allDifferent(letters))
cp.post(S >= 1)
cp.post(M >= 1)
#       1000*S + 100*E + 10*N + D  +  1000*M + 100*O + 10*R + E
#   == 10000*M + 1000*O + 100*N + 10*E + Y, as one weighted sum equal to 0:
terms = [S, E, N, D, M, O, R, E, M, O, N, E, Y]
coefs = [1000, 100, 10, 1, 1000, 100, 10, 1, -10000, -1000, -100, -10, -1]
cp.post(minicpp.sum(terms, coefs) == 0)

search = minicpp.DFSearch(cp, minicpp.firstFail(cp, letters))
found = []
search.onSolution(lambda: found.append([v.min for v in letters]))
search.solve()
s, e, n, d, m, o, r, y = found[0]
print(f"  {s}{e}{n}{d}\n+ {m}{o}{r}{e}\n= {m}{o}{n}{e}{y}   ({len(found)} solution)")
sys.exit(0 if found == [[9, 5, 6, 7, 1, 0, 8, 2]] else 1)
