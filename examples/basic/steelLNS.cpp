// steelLNS: the parts of Objective-CP's Clo/slabModel and Clo/slabLNSModel
// (Copyright (c) 2015 NICTA, Laurent Michel and Pascal Van Hentenryck,
// MPL 2.0) that steel.cpp does not have.
//
// Steel mill slab design (CSPLib prob038): assign orders (weight, color) to
// slabs; a slab holds at most two colors and its load is rounded up to the
// smallest available slab capacity, the difference being lost; minimize the
// total loss. steel.cpp has the same model and a complete search. This file
// adds, from objcp:
//  - the slab loads stated with the global bin-packing constraint
//    (load[s] == sum of the weights of the orders on slab s) instead of
//    reified weighted sums (slabModel and slabLNSModel);
//  - large neighbourhood search (slabLNSModel): each neighbourhood keeps every
//    order on its slab of the incumbent with probability `percent`% (90 in
//    objcp) and searches the rest under a failure limit (1000 in objcp);
//  - slabLNSModel's branching: the unbound order of smallest domain, ties
//    broken by largest weight; its values are the slabs already used plus
//    one unused slab picked at random (all unused slabs are symmetric);
//  - objcp's original CSPLib instance, data/steel/csplib038 (objcp's
//    slab.dat: 111 orders, 88 colors, 20 capacities), whose optimum is 0.
// It uses the lns combinator of search.hpp, as qaplns2.cpp does.
// slabModel's other difference, a 200-failure first dive before the complete
// search, does not change the model or the search space, so it is not here.
//
// Usage:
//   steelLNS [instance (data/steel/csplib038)] [nRestarts (200)]
//            [failureLimit (1000)] [percent (90)] [seed (random)]

#include <iostream>
#include <fstream>
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <functional>
#include <random>
#include <set>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "core/search.hpp"

int main(int argc, char* argv[])
{
   using namespace Factory;
   using V = std::vector<var<int>::Ptr>;
   const char* path      = argc > 1 ? argv[1] : "data/steel/csplib038";
   const int nRestarts    = argc > 2 ? atoi(argv[2]) : 200;
   const int failureLimit = argc > 3 ? atoi(argv[3]) : 1000;
   const int percent      = argc > 4 ? atoi(argv[4]) : 90;
   const unsigned seed    = argc > 5 ? (unsigned)atoi(argv[5]) : std::random_device{}();

   // Same format as steel.cpp's instances: #capacities, capacities, #colors,
   // #orders, then (weight, color) per order.
   std::ifstream data(path);
   if (!data) {
      std::cerr << "cannot open " << path << std::endl;
      return 2;
   }
   int nCapa;
   data >> nCapa;
   std::vector<int> capa(nCapa);
   for (auto& c : capa) data >> c;
   int nCol, nOrder;
   data >> nCol >> nOrder;
   std::vector<int> weight(nOrder), color(nOrder);
   for (int o = 0; o < nOrder; o++) {
      data >> weight[o] >> color[o];
      color[o] -= 1;
   }
   if (!data) {
      std::cerr << "malformed instance " << path << std::endl;
      return 2;
   }
   const int nSlab = nOrder;
   const int maxCapa = *std::max_element(capa.begin(), capa.end());
   // loss[l]: the smallest capacity >= l (or 0, an unused slab) minus l
   std::vector<int> loss(maxCapa + 1);
   for (int l = 0; l <= maxCapa; l++) {
      int m = l == 0 ? 0 : INT_MAX;
      for (int c : capa)
         if (c >= l) m = std::min(m, c - l);
      loss[l] = m;
   }

   CPSolver::Ptr cp = makeSolver();
   auto slab = intVarArray(cp, nOrder, 0, nSlab - 1);
   auto load = intVarArray(cp, nSlab, 0, maxCapa);
   cp->post(binPacking(load, slab, weight));
   for (int s = 0; s < nSlab; s++) {
      std::vector<var<bool>::Ptr> present;           // color c is on slab s
      for (int c = 0; c < nCol; c++) {
         std::vector<var<bool>::Ptr> on;
         for (int o = 0; o < nOrder; o++)
            if (color[o] == c) on.push_back(isEqual(slab[o], s));
         if (on.empty()) continue;
         auto p = makeBoolVar(cp);
         cp->post(isClause(p, on));
         present.push_back(p);
      }
      cp->post(sum(present) <= 2);
   }
   V losses;
   for (int s = 0; s < nSlab; s++)
      losses.push_back(element(loss, load[s]));
   auto totLoss = sum(losses);
   Objective::Ptr obj = minimize(totLoss);

   std::mt19937 gen(seed);
   // slabLNSModel's branching
   auto branching = [&]() -> Branches {
      int o = -1;
      long long bestKey = 0;
      for (int i = 0; i < nOrder; i++) {
         if (slab[i]->isBound()) continue;
         const long long key = ((long long)slab[i]->size() << 16) - weight[i];
         if (o < 0 || key < bestKey) { o = i; bestKey = key; }
      }
      if (o < 0)
         return Branches({});
      std::set<int> used;
      for (int i = 0; i < nOrder; i++)
         if (slab[i]->isBound()) used.insert(slab[i]->min());
      std::vector<int> avail;
      for (int s = 0; s < nSlab; s++)
         if (!used.count(s)) avail.push_back(s);
      std::set<int> values = used;
      if (!avail.empty())
         values.insert(avail[std::uniform_int_distribution<int>(0, (int)avail.size() - 1)(gen)]);
      auto x = slab[o];
      std::vector<std::function<void(void)>> alts;
      for (int s : values)
         if (x->contains(s))
            alts.push_back([cp, x, s] { cp->post(x == s); });
      if (alts.empty())
         alts.push_back([] { failNow(); });
      return Branches(alts);
   };

   std::vector<int> best(nOrder);
   auto capture = [&] {
      for (int o = 0; o < nOrder; o++)
         best[o] = slab[o]->min();
   };
   std::uniform_int_distribution<int> pct(0, 99);
   int nbRestarts = 0;
   auto freeze = [&] {
      nbRestarts++;
      for (int o = 0; o < nOrder; o++)
         if (pct(gen) < percent)
            cp->post(slab[o] == best[o]);
   };

   DFSearch search(cp, lns(cp, capture, freeze, branching,
                           [failureLimit](const SearchStatistics& s) {
                              return s.numberOfFailures() >= failureLimit;
                           }));
   int bestValue = -1;
   search.onSolution([&] {
      bestValue = totLoss->min();
      std::cout << "Total loss = " << bestValue << "\t(restart " << nbRestarts << ")" << std::endl;
   });
   // lns runs until stopped: stop after nRestarts neighbourhoods, or once the
   // loss reaches 0 (no solution can be better).
   auto stat = search.optimize(obj, [&](const SearchStatistics&) {
      return nbRestarts >= nRestarts || bestValue == 0;
   });

   std::cout << "Restarts: " << nbRestarts << std::endl;
   if (bestValue < 0) {
      std::cout << "Best: none found" << std::endl;
   } else {
      // Check the incumbent independently: colors, capacities, loss.
      std::vector<int> l(nSlab, 0);
      std::vector<std::set<int>> cols(nSlab);
      for (int o = 0; o < nOrder; o++) {
         l[best[o]] += weight[o];
         cols[best[o]].insert(color[o]);
      }
      int tot = 0;
      bool ok = true;
      for (int s = 0; s < nSlab; s++) {
         ok &= cols[s].size() <= 2 && l[s] <= maxCapa;
         if (l[s] <= maxCapa) tot += loss[l[s]];
      }
      std::cout << "Best: " << bestValue << (ok && tot == bestValue ? " (checked)" : " (CHECK FAILED)") << std::endl;
      std::cout << "Slabs:";
      for (int o = 0; o < nOrder; o++)
         std::cout << ' ' << best[o];
      std::cout << std::endl;
   }
   std::cout << stat << std::endl;
   cp.dealloc();
   return 0;
}
