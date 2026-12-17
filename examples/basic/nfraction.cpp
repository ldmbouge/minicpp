// nfraction: port of Objective-CP's Clo/nfraction/main.m (Copyright (c) 2015
// NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// CSPLib prob041: find distinct non-zero digits A..I with
//        A       D       G
//      ----- + ----- + ----- = 1
//       BC      EF      HI
// where BC = 10 B + C, and so on.
// Model: ad[0..8] = A..I in 1..9, alldifferent; denom[k] in 0..100 for BC,
// EF, HI; rhs = denom1 * denom2 * denom3 in 0..10^6;
//   A * denom2 * denom3 + D * denom1 * denom3 + G * denom1 * denom2 == rhs,
// with every product of variables a Product constraint (objcp's Prod and
// mul expressions decompose the same way).
// Search: all solutions; first fail on ad, values in increasing order
// (objcp's forall ... orderedBy domsize / tryall). There is no symmetry
// breaking, so each solution appears once per order of the three fractions.
//
// Usage:
//   nfraction

#include <iostream>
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
   auto ad = intVarArray(cp, 9, 1, 9);
   auto A = ad[0], B = ad[1], C = ad[2], D = ad[3], E = ad[4], F = ad[5],
        G = ad[6], H = ad[7], I = ad[8];
   auto denom = intVarArray(cp, 3, 0, 100);
   auto rhs = makeIntVar(cp, 0, 1000000);
   cp->post(allDifferent(ad));
   cp->post(sum(V{B * 10, C, -denom[0]}, 0));
   cp->post(sum(V{E * 10, F, -denom[1]}, 0));
   cp->post(sum(V{H * 10, I, -denom[2]}, 0));
   cp->post(mul(mul(denom[0], denom[1]), denom[2], rhs));
   cp->post(sum(V{mul(mul(A, denom[1]), denom[2]),
                  mul(mul(D, denom[0]), denom[2]),
                  mul(mul(G, denom[0]), denom[1]),
                  -rhs}, 0));

   DFSearch search(cp, firstFail(cp, ad));
   search.onSolution([&] {
      auto v = [](const var<int>::Ptr& x) { return x->min(); };
      std::cout << "Got a solution: " << v(A) << "/" << v(B) << v(C) << " + "
                << v(D) << "/" << v(E) << v(F) << " + "
                << v(G) << "/" << v(H) << v(I) << " = 1" << std::endl;
   });
   auto stat = search.solve();
   std::cout << stat << std::endl;
   return 0;
}
