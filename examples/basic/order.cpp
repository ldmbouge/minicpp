// order: port of Objective-CP's Clo/order/main.m (Copyright (c) 2015 NICTA,
// Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// A propagation stress test: n+1 variables x[0..n] over 0..n with the chain
// x[0] < x[1] < ... < x[n]. Bounds propagation alone fixes x[k] = k, so the
// search makes no choice; the interest is in the number of propagations
// (quadratic in n without a fixpoint-aware scheduler).
// Search: one solution, first fail on x (nothing left to label).
//
// Usage:
//   order [n (7)]

#include <iostream>
#include <cstdlib>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int n = argc > 1 ? atoi(argv[1]) : 7;
   if (n < 0) {
      std::cerr << "usage: " << argv[0] << " [n >= 0]\n";
      return 2;
   }
   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, n + 1, 0, n);
   for (int k = 0; k <= n - 1; k++)
      cp->post(x[k] < x[k + 1]);

   DFSearch search(cp, firstFail(cp, x));
   search.onSolution([&x] { std::cout << "solution: " << x << std::endl; });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() >= 1; });
   std::cout << stat << std::endl;
   return 0;
}
