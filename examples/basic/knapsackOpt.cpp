// knapsackOpt: port of Objective-CP's Clo/knapsackOpt/main.m (Copyright (c) 2015
// NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Multi-dimensional 0/1 knapsack, maximizing the profit (instances of OR-Library
// mknap1, in data/knapsack, whose files give the optimum).
// Model: x[j] in {0,1};
//  - for every dimension i: knapsack(x, r[i], c[i]) with c[i] in 0..b[i]
//    (domain consistent, see Knapsack);
//  - maximize sum_j p[j] * x[j].
// Search: the first unbound variable with the smallest domain (all are 0/1, so
// the first unbound one), branch and bound on the profit.
//  - search 0 (objcp's, written by hand there): x == 0 first, then x != 0;
//    it leaves items out first, so the first solutions are poor;
//  - search 1: x == 1 first, then x != 1; it packs items first, so the
//    profit climbs quickly and the bound prunes earlier.
// The optimum found is checked against the file's.
//
// Usage:
//   knapsackOpt [instance 0..5 (2)] [search 0: down first, 1: up first (0)] [data dir]
// Instances 0..5 are mknap1-0, -2, -3, -4, -5, -6 (objcp's -q0..-q5).

#include <iostream>
#include <string>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "core/search.hpp"
#include "mknap.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int which = argc > 1 ? atoi(argv[1]) : 2;
   const int up = argc > 2 ? atoi(argv[2]) : 0;
   const std::string dir = argc > 3 ? argv[3] : "data/knapsack";
   MKnap in;
   if (!mknapFile(which) || (up != 0 && up != 1) || !readMKnap(dir + "/" + mknapFile(which), in)) {
      std::cerr << "usage: " << argv[0] << " [instance 0..5] [search 0|1] [data dir]\n";
      return 2;
   }
   std::cout << "Instance " << mknapFile(which) << ": " << in.n << " items, " << in.m
             << " dimensions, optimum " << in.opt << ", search " << (up ? "up" : "down")
             << " first" << std::endl;

   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, in.n, 0, 1);
   for (int i = 0; i < in.m; i++)
      cp->post(knapsack(x, in.r[i], makeIntVar(cp, 0, in.b[i])));
   std::vector<var<int>::Ptr> profit;
   for (int j = 0; j < in.n; j++)
      profit.push_back(x[j] * in.p[j]);
   auto obj = sum(profit);

   int nbErrors = 0, best = -1;
   DFSearch search(cp, [cp, x, up]() -> Branches {
      auto xi = selectFirstFail(x);
      if (!xi) return Branches({});
      const int v = up ? xi->max() : xi->min();
      return [cp, xi, v] { cp->post(xi == v); }
           | [cp, xi, v] { cp->post(xi != v); };
   });
   search.onSolution([&] {
      std::vector<int> sol;
      for (auto& v : x) sol.push_back(v->min());
      int tot = 0;
      const bool ok = checkMKnap(in, sol, tot) && tot == obj->min();
      nbErrors += !ok;
      best = tot;
      std::cout << "Solution: profit " << tot << (ok ? "" : "  Check: FAILED") << std::endl;
   });
   auto stat = search.optimize(maximize(obj));
   const bool optimal = best == in.opt;
   std::cout << "Best: " << best << (optimal ? " == " : " != ") << in.opt << " (known optimum)" << std::endl
             << "Check: " << (nbErrors == 0 && optimal ? "passed" : "FAILED") << std::endl
             << stat << std::endl;
   return nbErrors == 0 && optimal ? 0 : 1;
}
