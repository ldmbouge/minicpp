#!/usr/bin/env python3
# Port of examples/gpu/rcpsp_cli.cu: the resource-constrained project scheduling
# problem (RCPSP), minimizing the makespan. Same options, model and output as the
# C++ version, so that both can be compared with diff (apart from the timings).
#
# -a picks the cumulative propagator. ER-GPU and ER-GPU2 run on the GPU backend of
# the build: Metal on macOS, CUDA elsewhere (ENABLE_GPU); the model is the same.
#
# Usage: rcpsp_cli.py -i instance.json [-t timeout] [-s FF|SML] [-a TT|ER|ER-GPU|ER-GPU2|TT+ER-GPU]
import argparse, builtins, json, time
from minicpp import *

parser = argparse.ArgumentParser(description="A MiniCPP-based RCPSP solver")
parser.add_argument("-i", dest="instance", required=True, help="Instance file path")
parser.add_argument("-t", dest="timeout", type=int, default=None, help="Timeout in seconds")
parser.add_argument("-s", dest="search", default="SML", choices=["FF", "SML"], help="Search heuristic")
parser.add_argument("-a", dest="algorithm", default="TT",
                    choices=["TT", "ER", "ER-GPU", "ER-GPU2", "TT+ER-GPU"],
                    help="Cumulative propagation algorithm")
args = parser.parse_args()

# Read instance
with open(args.instance) as f:
    data = json.load(f)
nRes = data["n_res"]       # the number of resources
rc = data["rc"]            # the resource capacities
nTasks = data["n_tasks"]   # the number of tasks
d = data["d"]              # the task durations
rr = data["rr"]            # the resource requirements, one row per resource
suc = data["suc"]          # the task successors

# Planning horizon
tMax = builtins.sum(d)     # minicpp's sum shadows the built-in one

# Variables
cp = makeSolver()
st = intVarArray(cp, nTasks, 0, tMax - 1)   # the task start times
makespan = makeIntVar(cp, 0, tMax)          # the project duration

# Precedence constraints
for i in range(nTasks):
    for j in suc[i]:
        cp.post(st[i] + d[i] <= st[j])

# Tasks that cannot overlap on some resource: one runs before the other
for i in range(nTasks):
    for j in range(i + 1, nTasks):
        for r in range(nRes):
            if rr[r][i] + rr[r][j] > rc[r]:
                ij = isLessOrEqual(st[i] + d[i], st[j])
                ji = isLessOrEqual(st[j] + d[j], st[i])
                cp.post(clause([ij, ji]))

# Cumulative resource constraints
for r in range(nRes):
    if args.algorithm == "TT":
        cp.post(cumulativeTT(st, d, rr[r], rc[r], CDevice.CPU))
    elif args.algorithm == "ER":
        cp.post(cumulativeER(st, d, rr[r], rc[r], CDevice.CPU))
    elif args.algorithm == "ER-GPU":
        cp.post(cumulativeER(st, d, rr[r], rc[r], CDevice.GPU))
    elif args.algorithm == "ER-GPU2":
        cp.post(cumulativeER(st, d, rr[r], rc[r], CDevice.GPU2))
    else:   # TT+ER-GPU
        cp.post(cumulativeTT(st, d, rr[r], rc[r], CDevice.CPU))
        cp.post(cumulativeER(st, d, rr[r], rc[r], CDevice.GPU))

# Makespan constraints
for i in range(nTasks):
    if len(suc[i]) == 0:
        cp.post(st[i] + d[i] <= makespan)

vars = list(st) + [makespan]

# Search: the branching runs in C++
if args.search == "FF":
    heuristic = firstFail(cp, vars)
else:
    heuristic = smallest(cp, vars)
search = DFSearch(cp, heuristic)

def show():
    print("Makespan = %d" % makespan.min)
    print("Starting Times = [" + ",".join(str(x.min) for x in st) + "]")
    print("---")
search.onSolution(show)

obj = minimize(makespan)
if args.timeout is None:
    stat = search.optimize(obj)
else:
    # A Python limit is called at every node: only pay for it when asked for.
    start = time.perf_counter()
    stat = search.optimize(obj, lambda s: time.perf_counter() - start > args.timeout)
print(stat)
