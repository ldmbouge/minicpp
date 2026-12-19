// b <=> (x == y) between two variables: every solution (x, y, b) is compared
// with brute-force enumeration, with b free, fixed to true and fixed to false.
// Checks must run in Release builds too (CMake's Release adds -DNDEBUG).
#undef NDEBUG
#include <iostream>
#include <cassert>
#include <set>
#include <tuple>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

using Tuple = std::tuple<int,int,int>;

std::set<Tuple> solveAll(const std::vector<int>& dx, const std::vector<int>& dy, int bFix) {
   using namespace Factory;
   CPSolver::Ptr cp = makeSolver();
   auto x = makeIntVar(cp, dx);
   auto y = makeIntVar(cp, dy);
   std::set<Tuple> sols;
   var<bool>::Ptr b;
   TRYFAIL
      b = isEqual(x, y);
      if (bFix >= 0) cp->post(b == (bool)bFix);
   ONFAIL
      cp.dealloc();
      return sols;
   ENDFAIL
   std::vector<var<int>::Ptr> vars = {x, y, b};
   DFSearch search(cp, firstFail(cp, vars));
   search.onSolution([&] { sols.insert({x->min(), y->min(), b->min()}); });
   search.solve();
   cp.dealloc();
   return sols;
}

int main() {
   const std::vector<std::vector<int>> doms = {{1}, {3}, {1, 2, 3}, {2, 4, 6}, {0, 1}, {5, 6, 7}, {-2, 0, 3}};
   int n = 0;
   for (auto& dx : doms)
      for (auto& dy : doms)
         for (int bFix : {-1, 0, 1}) {
            std::set<Tuple> exp;
            for (int a : dx)
               for (int c : dy) {
                  const int b = a == c;
                  if (bFix < 0 || b == bFix) exp.insert({a, c, b});
               }
            assert(solveAll(dx, dy, bFix) == exp);
            n++;
         }
   std::cout << "isEqual(x, y): " << n << " cases OK" << std::endl;
   return 0;
}
