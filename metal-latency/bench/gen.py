import json, random, sys
n, seed = int(sys.argv[1]), int(sys.argv[2]); random.seed(seed); R = 4
rc = [random.randint(10, 20) for _ in range(R)]
d = [random.randint(1, 10) for _ in range(n)]
rr = [[random.randint(1, rc[r] // 2) if random.random() < 0.6 else 0 for _ in range(n)] for r in range(R)]
suc = [sorted(set(random.sample(range(i + 1, n), min(n - i - 1, random.randint(1, 3))))) if i < n - 1 else [] for i in range(n)]
json.dump({"n_res": R, "rc": rc, "n_tasks": n, "d": d, "rr": rr, "suc": suc}, open(f"rand{n}.json", "w"))
