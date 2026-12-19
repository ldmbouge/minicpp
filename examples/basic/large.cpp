// large: port of Objective-CP's Clo/large/main.m (Copyright (c) 2015 NICTA,
// Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// A search stress test with no constraints: n 0/1 variables, labelled in
// order (smallest value first) until the first solution. It measures the
// cost of creating variables and of n nested choice points.
//
// Usage:
//   large [n (7)]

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
   if (n < 1) {
      std::cerr << "usage: " << argv[0] << " [n >= 1]\n";
      return 2;
   }
   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, n, 0, 1);
   // objcp's labelArray: variables in index order, values from the smallest.
   DFSearch search(cp, [cp, x]() -> Branches {
      for (int i = 0; i < (int)x.size(); i++)
         if (!x[i]->isBound()) {
            auto xi = x[i];
            const int v = xi->min();
            return [cp, xi, v] { cp->post(xi == v); }
                 | [cp, xi, v] { cp->post(xi != v); };
         }
      return Branches({});
   });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() >= 1; });
   std::cout << "#solutions: " << stat.numberOfSolutions() << std::endl;
   std::cout << stat << std::endl;
   return 0;
}
