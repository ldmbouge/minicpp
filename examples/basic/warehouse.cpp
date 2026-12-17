// warehouse: port of Objective-CP's Clo/warehouse/main.m (Copyright (c) 2015
// NICTA, Laurent Michel and Pascal Van Hentenryck, MPL 2.0).
//
// Warehouse location (the OPL book's example): choose which of 5 warehouses
// to open (fixed cost 30 each) and which open warehouse supplies each of 10
// stores, without exceeding the warehouses' capacities (number of stores
// served), minimizing fixed plus supply costs.
// Model: supp[s] in 0..4, cost[s] in 0..100, open[w] in 0..1;
//  - sum_s (supp[s] == w) <= cap[w];
//  - open[supp[s]] == 1 (element over the variables open);
//  - cost[s] == connection[s][supp[s]] (element over constants, domain
//    consistent);
//  - obj == sum_s cost[s] + 30 * sum_w open[w], minimized.
// objcp bounds obj by maxCost * sizeof(cap), the size of a pointer (8), so
// by 800 by accident; the bound here is the real maximum, 10*100 + 5*30.
// Search: label cost, then supp, then open, each by smallest domain first,
// smallest value first (objcp's labelArray orderedBy domsize).
//
// Usage:
//   warehouse
// The optimum is 383.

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
   const int fixed = 30, maxCost = 100, nbStores = 10, nbWarehouses = 5;
   const std::vector<int> cap = {1, 4, 2, 1, 3};
   const std::vector<std::vector<int>> connection = {
      {20, 24, 11, 25, 30}, {28, 27, 82, 83, 74}, {74, 97, 71, 96, 70},
      { 2, 55, 73, 69, 61}, {46, 96, 59, 83,  4}, {42, 22, 29, 67, 59},
      { 1,  5, 73, 59, 56}, {10, 73, 13, 43, 96}, {93, 35, 63, 85, 46},
      {47, 65, 55, 71, 95}};

   CPSolver::Ptr cp = makeSolver();
   auto cost = intVarArray(cp, nbStores, 0, maxCost);
   auto supp = intVarArray(cp, nbStores, 0, nbWarehouses - 1);
   auto open = intVarArray(cp, nbWarehouses, 0, 1);
   auto obj = makeIntVar(cp, 0, nbStores * maxCost + nbWarehouses * fixed);
   V terms(cost.begin(), cost.end());
   for (auto& o : open)
      terms.push_back(o * fixed);
   terms.push_back(-obj);
   cp->post(sum(terms, 0));
   for (int w = 0; w < nbWarehouses; w++) {
      std::vector<var<bool>::Ptr> served;
      for (int s = 0; s < nbStores; s++)
         served.push_back(isEqual(supp[s], w));
      cp->post(sum(served) <= cap[w]);
   }
   for (int s = 0; s < nbStores; s++) {
      cp->post(elementVar(open, supp[s]) == 1);
      cp->post(element(connection[s], supp[s], cost[s]));
   }

   DFSearch search(cp, [cp, cost, supp, open]() -> Branches {
      for (const auto* xs : {&cost, &supp, &open}) {
         auto x = selectMin(*xs,
                            [](const auto& v) { return v->size() > 1; },
                            [](const auto& v) { return v->size(); });
         if (x) {
            const int v = x->min();
            return [cp, x, v] { cp->post(x == v); }
                 | [cp, x, v] { cp->post(x != v); };
         }
      }
      return Branches({});
   });
   search.onSolution([&] {
      std::cout << "Solution: open " << open << " -- supp " << supp
                << " -- cost " << cost << " -- obj: " << obj->min() << std::endl;
   });
   auto stat = search.optimize(minimize(obj));
   std::cout << stat << std::endl;
   return 0;
}
