// perfect: port of Objective-CP's Clo/perfect/main.m (Copyright (c) 2015
// NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Perfect square packing: tile a 112 x 112 square with the 21 squares of
// sides 50, 42, 37, ..., 4, 2 (Duijvestijn's simple perfect squared square).
// Model: (x[i], y[i]) in 1..112 is the bottom-left corner of square i.
//  - x[i], y[i] <= s - side[i] + 1 (the square fits);
//  - no overlap: for i < j, one of the four "left of / right of / below /
//    above" relations holds (a clause over four reified inequalities);
//  - the redundant capacity constraints: every column k (resp. row k) is
//    covered exactly: sum_i side[i] * [k - side[i] + 1 <= x[i] <= k] == s.
// Search: all solutions, as in objcp: for every position p = 1..s and every
// square i in order, try x[i] = p, else x[i] != p; then the same on y.
// objcp emits a binary choice for every (p, i), including those where one
// branch fails at once (x[i] bound, or p not in its domain); those choices
// are skipped here, so the failure count is lower but the tree is otherwise
// the same.
//
// Usage:
//   perfect

#include <iostream>
#include <set>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int s = 112;
   const std::vector<int> side = {50, 42, 37, 35, 33, 29, 27, 25, 24, 19, 18,
                                  17, 16, 15, 11, 9,  8,  7,  6,  4,  2};
   const int nbSq = (int)side.size();

   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, nbSq, 1, s);
   auto y = intVarArray(cp, nbSq, 1, s);
   for (int i = 0; i < nbSq; i++) {
      cp->post(x[i] <= s - side[i] + 1);
      cp->post(y[i] <= s - side[i] + 1);
   }
   for (int i = 0; i < nbSq; i++)
      for (int j = i + 1; j < nbSq; j++)
         cp->post(clause({isLessOrEqual(x[i] + side[i], x[j]),
                          isLessOrEqual(x[j] + side[j], x[i]),
                          isLessOrEqual(y[i] + side[i], y[j]),
                          isLessOrEqual(y[j] + side[j], y[i])}));
   // Square i covers column k iff k - side[i] + 1 <= x[i] <= k.
   auto covers = [&](var<int>::Ptr v, int i, int k) {
      std::set<int> S;
      for (int p = k - side[i] + 1; p <= k; p++)
         S.insert(p);
      return isMember(v, S);
   };
   for (int k = 1; k <= s; k++) {
      std::vector<var<int>::Ptr> cx, cy;
      for (int i = 0; i < nbSq; i++) {
         cx.push_back(covers(x[i], i, k) * side[i]);
         cy.push_back(covers(y[i], i, k) * side[i]);
      }
      cp->post(sum(cx, s));
      cp->post(sum(cy, s));
   }

   // First (p, i) in lexicographic order, on x then on y, with v[i] unbound
   // and p in its domain.
   DFSearch search(cp, [=]() -> Branches {
      for (const auto* v : {&x, &y})
         for (int p = 1; p <= s; p++)
            for (int i = 0; i < nbSq; i++) {
               auto xi = (*v)[i];
               if (!xi->isBound() && xi->contains(p))
                  return [cp, xi, p] { cp->post(xi == p); }
                       | [cp, xi, p] { cp->post(xi != p); };
            }
      return Branches({});
   });
   search.onSolution([&] {
      std::cout << "x = " << x << std::endl;
      std::cout << "y = " << y << std::endl;
   });
   auto stat = search.solve();
   std::cout << stat << std::endl;
   return 0;
}
