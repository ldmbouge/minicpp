// GAP: port of Objective-CP's Clo/GAP/main.m (Copyright (c) 2015 NICTA, Laurent
// Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Generalized assignment: assign each of n items to one of m knapsacks, within
// each knapsack's capacity, minimizing the total cost.
// Data (objcp's): m = 2, n = 6, generated with srand(147) and rand(): weights in
// 1..8, costs in 1..12, capacities in 100..399. rand() is the C library's, so the
// data is objcp's only on the same platform (macOS).
// Model: x[i][j] in {0,1} (item j in knapsack i);
//  - knapsack(x[i], w[i], cap[i]) with cap[i] in 0..c[i] (see Knapsack);
//  - sum_i x[i][j] == 1 for every item j;
//  - minimize sum_ij p[i][j] * x[i][j].
// objcp relaxes the assignment constraints (Lagrangian relaxation); here the
// model is solved by branch and bound: first fail, smallest value first.
// The optimum is checked against brute-force enumeration of the m^n assignments.
//
// Usage:
//   GAP [m (2)] [n (6)] [seed (147)]

#include <cstdlib>
#include <iostream>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int m = argc > 1 ? atoi(argv[1]) : 2;
   const int n = argc > 2 ? atoi(argv[2]) : 6;
   const unsigned seed = argc > 3 ? (unsigned)atoi(argv[3]) : 147;
   const int MAX_WGHT = 8, MAX_PRFT = 12, CAP_LOW = 100, CAP_RNG = 300;
   if (m < 1 || n < 1) {
      std::cerr << "usage: " << argv[0] << " [m] [n] [seed]\n";
      return 2;
   }
   srand(seed);
   std::vector<std::vector<int>> w(m, std::vector<int>(n)), p(m, std::vector<int>(n));
   std::vector<int> c(m);
   for (auto& row : w)
      for (auto& v : row) v = rand() % MAX_WGHT + 1;
   for (auto& row : p)
      for (auto& v : row) v = rand() % MAX_PRFT + 1;
   for (auto& v : c) v = rand() % CAP_RNG + CAP_LOW;
   auto print = [](const char* what, const std::vector<std::vector<int>>& a) {
      std::cout << what << std::endl;
      for (auto& row : a) {
         for (int v : row) std::cout << v << " ";
         std::cout << std::endl;
      }
   };
   print("weights", w);
   print("costs", p);
   std::cout << "capacities";
   for (int v : c) std::cout << " " << v;
   std::cout << std::endl;

   CPSolver::Ptr cp = makeSolver();
   std::vector<std::vector<var<int>::Ptr>> x(m);
   std::vector<var<int>::Ptr> all, cost;
   for (int i = 0; i < m; i++) {
      auto xi = intVarArray(cp, n, 0, 1);
      x[i].assign(xi.begin(), xi.end());
      for (int j = 0; j < n; j++) {
         all.push_back(x[i][j]);
         cost.push_back(x[i][j] * p[i][j]);
      }
      cp->post(knapsack(x[i], w[i], makeIntVar(cp, 0, c[i])));
   }
   for (int j = 0; j < n; j++) {
      std::vector<var<int>::Ptr> col;
      for (int i = 0; i < m; i++) col.push_back(x[i][j]);
      cp->post(sum(col, 1));
   }
   auto obj = sum(cost);

   int best = -1;
   std::vector<int> bestBin;
   DFSearch search(cp, firstFail(cp, all));
   search.onSolution([&] {
      best = obj->min();
      bestBin.assign(n, -1);
      for (int i = 0; i < m; i++)
         for (int j = 0; j < n; j++)
            if (x[i][j]->min() == 1) bestBin[j] = i;
      std::cout << "Solution: cost " << best << " -- knapsack of each item:";
      for (int b : bestBin) std::cout << " " << b;
      std::cout << std::endl;
   });
   auto stat = search.optimize(minimize(obj));

   // Brute force: every assignment of the n items to the m knapsacks.
   long long total = 1;
   for (int j = 0; j < n; j++) total *= m;
   int opt = -1;
   for (long long code = 0; code < total; code++) {
      std::vector<int> load(m, 0);
      int tot = 0;
      long long k = code;
      for (int j = 0; j < n; j++, k /= m) {
         const int i = (int)(k % m);
         load[i] += w[i][j];
         tot += p[i][j];
      }
      bool ok = true;
      for (int i = 0; i < m; i++) ok &= load[i] <= c[i];
      if (ok && (opt < 0 || tot < opt)) opt = tot;
   }
   // The reported assignment itself: one knapsack per item, capacities, cost.
   bool valid = best >= 0 && (int)bestBin.size() == n;
   if (valid) {
      std::vector<int> load(m, 0);
      int tot = 0;
      for (int j = 0; j < n; j++) {
         valid &= bestBin[j] >= 0;
         if (bestBin[j] < 0) break;
         load[bestBin[j]] += w[bestBin[j]][j];
         tot += p[bestBin[j]][j];
      }
      for (int i = 0; i < m; i++) valid &= load[i] <= c[i];
      valid &= tot == best;
   }
   const bool passed = valid && best == opt;
   std::cout << "Best: " << best << ", brute force: " << opt << std::endl
             << "Check: " << (passed ? "passed" : "FAILED") << std::endl
             << stat << std::endl;
   return passed ? 0 : 1;
}
