// vietnameseSnake: port of Objective-CP's Clo/vietnameseSnake/main.m
// (Copyright (c) 2015 NICTA, Laurent Michel and Pascal Van Hentenryck,
// MPL 2.0).
//
// The "Vietnamese snake" puzzle: place the digits 1..9, each once, in
//    x1 + 13 x2 / x3 + x4 + 12 x5 - x6 - 11 + x7 x8 / x9 - 10 == 66.
// As in objcp, the divisions are integer divisions (truncated), and x7 x8/x9
// is read x7 * (x8 / x9); the puzzle's intended reading uses exact rational
// arithmetic and has a different solution set.
// Model: x[1..9] in 1..9, alldifferent; the divisions are Factory::div
// (objcp's decomposition x = q*y + r, |r| < |y|), the products Product
// constraints, and the whole equation one linear sum.
// Search: all solutions, labelling x in order, smallest value first (objcp's
// labelArray). Each solution is checked against the formula, as objcp does.
//
// Usage:
//   vietnameseSnake

#include <iostream>
#include <cstdlib>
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
   auto xs = intVarArray(cp, 9, 1, 9);
   auto x = [&xs](int i) { return xs[i - 1]; };   // objcp's x[1..9]

   // x1 + (13 x2)/x3 + x4 + 12 x5 - x6 + x7 (x8/x9) == 66 + 11 + 10
   cp->post(sum(V{x(1), div(x(2) * 13, x(3)), x(4), x(5) * 12, -x(6),
                  mul(x(7), div(x(8), x(9)))}, 87));
   cp->post(allDifferent(xs));

   DFSearch search(cp, [cp, xs]() -> Branches {
      for (const auto& xi : xs)
         if (!xi->isBound()) {
            const int v = xi->min();
            return [cp, xi, v] { cp->post(xi == v); }
                 | [cp, xi, v] { cp->post(xi != v); };
         }
      return Branches({});
   });
   search.onSolution([&] {
      int s[10];
      for (int i = 1; i <= 9; i++)
         s[i] = x(i)->min();
      const int v = s[1] + (s[2] * 13) / s[3] + s[4] + s[5] * 12 - s[6] - 11 + s[7] * (s[8] / s[9]) - 10;
      if (v != 66) {
         std::cerr << "bad solution: " << xs << " gives " << v << std::endl;
         std::exit(1);
      }
   });
   auto stat = search.solve();
   std::cout << "#solutions: " << stat.numberOfSolutions() << std::endl;
   std::cout << stat << std::endl;
   return 0;
}
