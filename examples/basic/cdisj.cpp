/*
 * mini-cp is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License  v3
 * as published by the Free Software Foundation.
 *
 * mini-cp is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY.
 * See the GNU Lesser General Public License  for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with mini-cp. If not, see http://www.gnu.org/licenses/lgpl-3.0.en.html
 *
 * Copyright (c)  2018. by Laurent Michel, Pierre Schaus, Pascal Van Hentenryck
 */

// Port of objcp's Clo/cdisj/main.m: m = max(x,y) stated as
//    x <= m, y <= m, (m == x) \/ (m == y)     (a constructive disjunction)
// with x in 5..10, y in 4..11, m in 0..20. The disjunction narrows m to 5..11 at the
// root (the inequalities alone give 5..20). Enumerates all solutions labeling x, y, m
// in that order (objcp's [cps label:x]; [cps label:y]; [cps label:m]) and checks each.

#include <iostream>
#include <algorithm>
#include "core/solver.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

int main(int argc,char* argv[])
{
   using namespace Factory;
   CPSolver::Ptr cp = makeSolver();
   auto x = makeIntVar(cp,5,10);
   auto y = makeIntVar(cp,4,11);
   auto m = makeIntVar(cp,0,20);
   cp->post(x <= m);
   cp->post(y <= m);
   auto cd = cdisj(cp);
   cd->clause([&](CDisjunction::Clause& c) { c.post(equal(c[m],c[x],0)); });
   cd->clause([&](CDisjunction::Clause& c) { c.post(equal(c[m],c[y],0)); });
   cp->post(cd);
   std::cout << "root: x = " << x << ", y = " << y << ", m = " << m << std::endl;

   // label x, then y, then m (each from its smallest value)
   DFSearch search(cp,inputOrderIncreasing(cp,{x,y,m}));
   int nbSol = 0, nbWrong = 0;
   search.onSolution([&] {
      std::cout << x->min() << " " << y->min() << " " << m->min() << std::endl;
      nbSol++;
      nbWrong += m->min() != std::max(x->min(),y->min());
   });
   auto stat = search.solve();
   std::cout << "#sol = " << nbSol << std::endl << stat << std::endl;
   const bool ok = nbWrong == 0 && nbSol == 6 * 8;   // every (x,y) pair, exactly once
   std::cout << "Check: " << (ok ? "passed" : "FAILED") << std::endl;
   return ok ? 0 : 1;
}
