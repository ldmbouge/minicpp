# Large neighbourhood search on a quadratic assignment problem: place n facilities on n
# locations, minimizing sum of flow[i][j] * dist[loc(i)][loc(j)].
import random
import sys
import minicpp

n = 9
rnd = random.Random(1)
flow = [[0 if i == j else rnd.randint(0, 9) for j in range(n)] for i in range(n)]
dist = [[abs(i // 3 - j // 3) + abs(i % 3 - j % 3) for j in range(n)] for i in range(n)]

cp = minicpp.makeSolver()
loc = minicpp.intVarArray(cp, n, n)
cp.post(minicpp.allDifferent(loc))
cost = minicpp.sum([flow[i][j] * minicpp.element(dist, loc[i], loc[j])
                    for i in range(n) for j in range(n) if flow[i][j]])

best = [0] * n
def capture():                          # at each solution: remember it
    for i in range(n):
        best[i] = loc[i].min

iterations = 0
def freeze():                           # each iteration: keep about 2/3 of the last solution
    global iterations
    iterations += 1
    for i in range(n):
        if rnd.random() < 0.66:
            cp.post(loc[i] == best[i])  # may fail: the iteration is then skipped

neighbourhood = minicpp.lns(cp, capture, freeze, minicpp.firstFail(cp, loc),
                            lambda s: s.numberOfFailures() >= 50)
search = minicpp.DFSearch(cp, neighbourhood)
values = []
search.onSolution(lambda: values.append(cost.min))
search.optimize(minicpp.minimize(cost), lambda s: iterations >= 200)
print("first:", values[0], " best:", values[-1], " improvements:", len(values),
      " iterations:", iterations)
sys.exit(0 if values == sorted(values, reverse=True) and values[-1] < values[0] else 1)
