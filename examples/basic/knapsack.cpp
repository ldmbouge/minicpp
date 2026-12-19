// knapsack: port of Objective-CP's Clo/knapsack/main.m (Copyright (c) 2015
// NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Multi-dimensional 0/1 knapsack as a satisfaction problem: find items whose
// profit is exactly the known optimum while every dimension stays within its
// capacity (instances of OR-Library mknap1, in data/knapsack).
// Model: x[j] in {0,1};
//  - sum_j p[j] * x[j] == opt;
//  - for every dimension i: sum_j r[i][j] * x[j] <= b[i]
//    (linear sums, objcp's model: its knapsack constraints are commented out;
//    model 1 posts knapsack(x, r[i], c[i]) with c[i] in 0..b[i] instead).
// Search: first fail (smallest domain, first index), smallest value first; the
// first solution stops the search. objcp's scheme uses -h1 (impact-based
// search, which minicpp lacks); compare with objcp's -h0 (first fail).
//
// Usage:
//   knapsack [instance 0..5 (2)] [model 0: sums, 1: knapsack constraints (0)] [data dir]
// Instances 0..5 are mknap1-0, -2, -3, -4, -5, -6 (objcp's -q0..-q5).

#include <iostream>
#include <string>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"
#include "mknap.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int which = argc > 1 ? atoi(argv[1]) : 2;
   const int model = argc > 2 ? atoi(argv[2]) : 0;
   const std::string dir = argc > 3 ? argv[3] : "data/knapsack";
   MKnap in;
   if (!mknapFile(which) || (model != 0 && model != 1) ||
       !readMKnap(dir + "/" + mknapFile(which), in)) {
      std::cerr << "usage: " << argv[0] << " [instance 0..5] [model 0|1] [data dir]\n";
      return 2;
   }
   std::cout << "Instance " << mknapFile(which) << ": " << in.n << " items, " << in.m
             << " dimensions, profit " << in.opt << std::endl;

   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, in.n, 0, 1);
   std::vector<var<int>::Ptr> profit;
   for (int j = 0; j < in.n; j++)
      profit.push_back(x[j] * in.p[j]);
   cp->post(sum(profit, in.opt));
   for (int i = 0; i < in.m; i++) {
      if (model == 0) {
         std::vector<var<int>::Ptr> lhs;
         for (int j = 0; j < in.n; j++)
            lhs.push_back(x[j] * in.r[i][j]);
         cp->post(sum(lhs) <= in.b[i]);
      } else
         cp->post(knapsack(x, in.r[i], makeIntVar(cp, 0, in.b[i])));
   }

   int nbErrors = 0;
   DFSearch search(cp, firstFail(cp, x));
   search.onSolution([&] {
      std::vector<int> sol;
      for (auto& v : x) sol.push_back(v->min());
      int tot = 0;
      const bool ok = checkMKnap(in, sol, tot) && tot == in.opt;
      nbErrors += !ok;
      std::cout << "Solution: " << x << " profit " << tot << " == " << in.opt << std::endl
                << "Check: " << (ok ? "passed" : "FAILED") << std::endl;
   });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() > 0; });
   std::cout << stat << std::endl;
   return nbErrors == 0 && stat.numberOfSolutions() > 0 ? 0 : 1;
}
