// grocery: port of Objective-CP's Clo/grocery/main.m (Copyright (c) 2015
// NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// The "7-11" puzzle: a customer buys four items at a convenience store. The
// cashier multiplies the four prices instead of adding them and gets $7.11;
// adding them also gives $7.11. What are the prices?
// Model (prices in cents): x[0..3] in 0..711,
//  - x0 + x1 + x2 + x3 == 711;
//  - x0 * x1 * x2 * x3 == 711 * 100^3 (the product of four prices in dollars
//    is 7.11, so in cents it is 711 * 10^6). objcp chains the products
//    ((x0*x1)*x2)*x3 over bounds-only intermediate variables; minicpp's
//    domains are dense, and a variable over 0..2^31 does not fit in memory.
//    The product is paired instead: a = x0*x1, b = x2*x3 (each at most
//    711^2 values) and a*b == 711 * 10^6;
//  - x0 < x1 < x2 < x3 (objcp's symmetry breaking).
// Search: all solutions, by domain splitting as objcp's splitUpFF: pick the
// unbound variable of smallest domain, try x > mid first, then x <= mid.
//
// Usage:
//   grocery

#include <iostream>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   const int t = 711;
   CPSolver::Ptr cp = makeSolver();
   auto x = intVarArray(cp, 4, 0, t);
   cp->post(sum(x, t));
   auto a = mul(x[0], x[1]);
   auto b = mul(x[2], x[3]);
   cp->post(mul(a, b, makeIntVar(cp, t * 100 * 100 * 100, t * 100 * 100 * 100)));
   for (int i = 0; i < 3; i++)
      cp->post(x[i] < x[i + 1]);

   DFSearch search(cp, [cp, x]() -> Branches {
      auto xi = selectMin(x,
                          [](const auto& v) { return v->size() > 1; },
                          [](const auto& v) { return v->size(); });
      if (!xi)
         return Branches({});
      const int mid = (xi->min() + xi->max()) / 2;
      return [cp, xi, mid] { cp->post(xi >= mid + 1); }
           | [cp, xi, mid] { cp->post(xi <= mid); };
   });
   search.onSolution([&x] {
      for (int i = 0; i < 4; i++)
         std::cout << "Sol: x[" << i << "] = " << x[i]->min() << std::endl;
   });
   auto stat = search.solve();
   std::cout << stat << std::endl;
   return 0;
}
