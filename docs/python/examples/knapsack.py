# A 0/1 knapsack: choose items of maximum profit within a weight capacity.
import sys
import minicpp

profit = [10, 13, 18, 31, 7, 15, 21, 9]
weight = [11, 15, 20, 35, 10, 33, 18, 12]
capacity = 80
n = len(profit)

cp = minicpp.makeSolver()

# The variables.
x = minicpp.intVarArray(cp, n, 0, 1)                     # x[j] == 1: item j is taken
load = minicpp.makeIntVar(cp, 0, capacity)               # the weight taken
total = minicpp.makeIntVar(cp, 0, sum(profit))           # the profit

# The model.
cp.post(minicpp.knapsack(x, weight, load))
cp.post(minicpp.sum([x[j] * profit[j] for j in range(n)], total))   # x[j] * profit[j]: a view
cp.post(minicpp.knapsackLPBound(x, profit, weight, capacity, total))   # optional, prunes more

# Branch on the unbound x[j] with the best profit/weight ratio, taking the item first.
branching = minicpp.forall(cp, range(n),
                           lambda j: not x[j].isBound,
                           lambda j: -profit[j] / weight[j],
                           lambda j: minicpp.label(cp, x[j], lambda v: -v))
search = minicpp.DFSearch(cp, branching)
best = []
search.onSolution(lambda: best.append((total.min, [j for j in range(n) if x[j].min == 1])))
stats = search.optimize(minicpp.maximize(total))
for value, items in best:
    print("profit", value, "items", items)
print("optimal:", stats.getCompleted(), " nodes:", stats.numberOfNodes())
# Check against all 2^n subsets.
brute = max(sum(profit[j] for j in range(n) if s >> j & 1) for s in range(1 << n)
            if sum(weight[j] for j in range(n) if s >> j & 1) <= capacity)
sys.exit(0 if best[-1][0] == brute and stats.getCompleted() else 1)
