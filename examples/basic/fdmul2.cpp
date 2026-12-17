// fdmul2: port of Objective-CP's Clo/fdmul2/main.m (Copyright (c) 2015 NICTA,
// Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// The same puzzle as fdmul (a long multiplication in which each digit 0..9
// occurs exactly twice among the 20 digits), stated with whole numbers
// instead of column carries:
//
//              x2  x1  x0
//        *     x5  x4  x3
//        ----------------
//              x8  x7  x6
//          x11 x10 x9
//      x14 x13 x12
//      ------------------
//      x19 x18 x17 x16 x15
//
// Model: m = x0 + 10 x1 + 100 x2 (a fresh variable in 0..999);
//   m * x3 == x6  + 10 x7  + 100 x8,
//   m * x4 == x9  + 10 x10 + 100 x11,
//   m * x5 == x12 + 10 x13 + 100 x14,
//   x15 + 10 x16 + ... + 10^4 x19 == the shifted sum of the partial products;
// and a (bounds) cardinality constraint: every digit exactly twice.
// Search: first solution, first fail on x (objcp's createFF heuristic).
//
// Usage:
//   fdmul2

#include <iostream>
#include <map>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   using V = std::vector<var<int>::Ptr>;
   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, 20, 0, 9);
   std::map<int, int> twice;
   for (int d = 0; d <= 9; d++)
      twice[d] = 2;
   cp->post(cardinality(x, twice, twice));

   auto m = makeIntVar(cp, 0, 999);
   cp->post(sum(V{x[0], x[1] * 10, x[2] * 100, -m}, 0));
   // m * x[k] == x[f] + 10 x[f+1] + 100 x[f+2]
   for (auto [k, f] : {std::pair{3, 6}, {4, 9}, {5, 12}})
      cp->post(sum(V{mul(m, x[k]), -x[f], x[f + 1] * -10, x[f + 2] * -100}, 0));
   // sum_{i=1..5} 10^(i-1) x[14+i] == sum_{i=6..14} coefs[i-6] x[i]
   const int coefs[9] = {1, 10, 100, 10, 100, 1000, 100, 1000, 10000};
   V t;
   for (int i = 1, p = 1; i <= 5; i++, p *= 10)
      t.push_back(x[14 + i] * p);
   for (int i = 6; i <= 14; i++)
      t.push_back(x[i] * -coefs[i - 6]);
   cp->post(sum(t, 0));

   DFSearch search(cp, firstFail(cp, x));
   search.onSolution([&] {
      auto d = [&](int i) { return x[i]->min(); };
      std::cout << "Solution: " << x << std::endl;
      std::cout << "        " << d(2) << " " << d(1) << " " << d(0) << "\n"
                << "        " << d(5) << " " << d(4) << " " << d(3) << "\n"
                << "* --------------\n"
                << "        " << d(8) << " " << d(7) << " " << d(6) << "\n"
                << "      " << d(11) << " " << d(10) << " " << d(9) << "\n"
                << "    " << d(14) << " " << d(13) << " " << d(12) << "\n"
                << "    " << d(19) << " " << d(18) << " " << d(17) << " " << d(16) << " " << d(15)
                << std::endl;
   });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() >= 1; });
   std::cout << stat << std::endl;
   return 0;
}
