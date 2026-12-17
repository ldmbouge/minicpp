// fdmul: port of Objective-CP's Clo/fdmul/main.m (Copyright (c) 2015 NICTA,
// Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// A long multiplication puzzle in which each digit 0..9 occurs exactly twice
// among the 20 digits:
//
//              x2  x1  x0
//        *     x5  x4  x3
//        ----------------
//              x8  x7  x6        (x2 x1 x0) * x3
//          x11 x10 x9            (x2 x1 x0) * x4
//      x14 x13 x12               (x2 x1 x0) * x5
//      ------------------
//      x19 x18 x17 x16 x15
//
// Model: column by column, with carries c[0..8] in 0..9. Each digit product
// x[i] * x[j] is a Product constraint; the column equations are linear:
//   x0*x3          == x6  + 10 c0
//   x1*x3 + c0     == x7  + 10 c1
//   x2*x3 + c1     == x8
//   (same for x4 -> x9..x11 with c2, c3 and x5 -> x12..x14 with c4, c5)
//   x6 == x15,  x7 + x9 == x16 + 10 c6,
//   x8 + x10 + x12 + c6 == x17 + 10 c7,  x11 + x13 + c7 == x18 + 10 c8,
//   x14 + c8 == x19;
// and a domain consistent cardinality constraint: every digit exactly twice.
// Search: first solution; label x in order, then c (objcp's labelArray:
// smallest value first).
//
// Usage:
//   fdmul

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
   auto c = intVarArray(cp, 9, 0, 9);
   std::map<int, int> twice;
   for (int d = 0; d <= 9; d++)
      twice[d] = 2;
   cp->post(cardinalityDC(x, twice, twice));

   // a*b + carryIn == digit + 10 * carryOut, with optional carries.
   auto column = [&](var<int>::Ptr a, var<int>::Ptr b, var<int>::Ptr carryIn,
                     var<int>::Ptr digit, var<int>::Ptr carryOut) {
      V t = {mul(a, b), -digit};
      if (carryIn) t.push_back(carryIn);
      if (carryOut) t.push_back(carryOut * -10);
      cp->post(sum(t, 0));
   };
   column(x[0], x[3], nullptr, x[6], c[0]);
   column(x[1], x[3], c[0], x[7], c[1]);
   column(x[2], x[3], c[1], x[8], nullptr);

   column(x[0], x[4], nullptr, x[9], c[2]);
   column(x[1], x[4], c[2], x[10], c[3]);
   column(x[2], x[4], c[3], x[11], nullptr);

   column(x[0], x[5], nullptr, x[12], c[4]);
   column(x[1], x[5], c[4], x[13], c[5]);
   column(x[2], x[5], c[5], x[14], nullptr);

   cp->post(x[6] == x[15]);
   cp->post(sum(V{x[7], x[9], -x[16], c[6] * -10}, 0));
   cp->post(sum(V{x[8], x[10], x[12], c[6], -x[17], c[7] * -10}, 0));
   cp->post(sum(V{x[11], x[13], c[7], -x[18], c[8] * -10}, 0));
   cp->post(sum(V{x[14], c[8], -x[19]}, 0));

   V all(x.begin(), x.end());
   all.insert(all.end(), c.begin(), c.end());
   DFSearch search(cp, [cp, all]() -> Branches {
      for (const auto& v : all)
         if (!v->isBound()) {
            const int a = v->min();
            return [cp, v, a] { cp->post(v == a); }
                 | [cp, v, a] { cp->post(v != a); };
         }
      return Branches({});
   });
   search.onSolution([&] {
      auto d = [&](int i) { return x[i]->min(); };
      std::cout << "Solution: " << x << std::endl;
      std::cout << "        " << d(2) << " " << d(1) << " " << d(0) << "\n"
                << "  *     " << d(5) << " " << d(4) << " " << d(3) << "\n"
                << "  --------------\n"
                << "        " << d(8) << " " << d(7) << " " << d(6) << "\n"
                << "      " << d(11) << " " << d(10) << " " << d(9) << "\n"
                << "    " << d(14) << " " << d(13) << " " << d(12) << "\n"
                << "  --------------\n"
                << "    " << d(19) << " " << d(18) << " " << d(17) << " " << d(16) << " " << d(15)
                << std::endl;
   });
   auto stat = search.solve([](const SearchStatistics& s) { return s.numberOfSolutions() >= 1; });
   std::cout << stat << std::endl;
   return 0;
}
