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
 *
 * Tests for LexChainBit: x[i] is the bin of item i, and the bins are used in order of their
 * first item (bin c+1 is used only after an earlier item is in bin c; item 0 is in bin 0).
 * The assignments it accepts are the restricted growth strings: x[i] <= 1 + max(x[0..i-1]).
 */

#undef NDEBUG   // keep asserts in Release builds
#include <iostream>
#include <cassert>
#include <random>
#include <algorithm>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"
#include "constraints/lexchainbit.hpp"

using namespace Factory;   // the constraint operators (x != v, x == v)

using Rows = std::vector<var<int>::Ptr>;
using Doms = std::vector<std::vector<int>>;   // per row, the values still in its domain

// n items, each in a bin 0..m-1
static Rows makeRows(CPSolver::Ptr cp,int n,int m) {
   Rows x;
   for (int i = 0; i < n; i++)
      x.push_back(Factory::makeIntVar(cp,0,m - 1));
   return x;
}

// True when every item's bin is at most one more than the largest bin before it.
static bool isRestrictedGrowth(const std::vector<int>& bins) {
   int maxSoFar = -1;
   for (int b : bins) {
      if (b > maxSoFar + 1)
         return false;
      maxSoFar = std::max(maxSoFar,b);
   }
   return true;
}

static Doms domsOf(const Rows& x,int m) {
   Doms d(x.size());
   for (auto i = 0u; i < x.size(); i++)
      for (int v = 0; v < m; v++)
         if (x[i]->contains(v))
            d[i].push_back(v);
   return d;
}

// At the root, item r can only be in bins 0..r: item 0 is in bin 0.
static void testRoot() {
   CPSolver::Ptr cp = Factory::makeSolver();
   int const n = 5;
   int const m = 4;
   auto x = makeRows(cp,n,m);
   cp->post(new (cp) LexChainBit(x));
   for (int r = 0; r < n; r++) {
      assert(x[r]->min() == 0);
      assert(x[r]->max() == std::min(r,m - 1));
   }
   assert(x[0]->isBound());
   cp.dealloc();
}

// No item can take bin 1: bin 1 is empty, so are the bins after it, and every item is in bin 0.
static void testEmptyBin() {
   CPSolver::Ptr cp = Factory::makeSolver();
   auto x = makeRows(cp,5,4);
   cp->post(new (cp) LexChainBit(x));
   for (auto& xi : x)
      cp->post(xi != 1);
   for (auto& xi : x) {
      assert(xi->isBound());
      assert(xi->min() == 0);
   }
   cp.dealloc();
}

// Item 2 is in bin 2, so bin 1 needs an earlier item: putting item 1 in bin 0 fails.
static void testBinNeedsEarlierItem() {
   CPSolver::Ptr cp = Factory::makeSolver();
   auto x = makeRows(cp,4,4);
   cp->post(new (cp) LexChainBit(x));
   cp->post(x[2] == 2);
   bool failed = false;
   TRYFAIL
      cp->post(x[1] == 0);
   ONFAIL
      failed = true;
   ENDFAIL
   assert(failed);
   cp.dealloc();
}

// The number of solutions of n items over m bins, by brute force over the domains d.
static int countByEnumeration(const Doms& d) {
   int count = 0;
   std::vector<int> bins(d.size());
   std::vector<size_t> pos(d.size(),0);
   for (auto& di : d)
      if (di.empty())
         return 0;
   while (true) {
      for (auto i = 0u; i < d.size(); i++)
         bins[i] = d[i][pos[i]];
      if (isRestrictedGrowth(bins))
         count++;
      size_t i = 0;
      while (i < d.size() && ++pos[i] == d[i].size()) {
         pos[i] = 0;
         i++;
      }
      if (i == d.size())
         return count;
   }
}

// Every solution is a restricted growth string, and none is lost:
// 6 items over 4 bins have S(6,1)+S(6,2)+S(6,3)+S(6,4) = 1+31+90+65 = 187 (Stirling numbers).
static void testEnumerate() {
   CPSolver::Ptr cp = Factory::makeSolver();
   int const n = 6;
   int const m = 4;
   auto x = makeRows(cp,n,m);
   cp->post(new (cp) LexChainBit(x));
   DFSearch search(cp,firstFail(cp,x));
   search.onSolution([&]() {
      std::vector<int> bins;
      for (auto& xi : x)
         bins.push_back(xi->min());
      assert(isRestrictedGrowth(bins));
   });
   auto stat = search.solve();
   assert(stat.numberOfSolutions() == 187);
   assert(countByEnumeration(Doms(n,{0,1,2,3})) == 187);
   cp.dealloc();
}

// Random holes, removed after posting: the search finds exactly the brute-force solutions.
static void testRandomCounts() {
   std::mt19937 gen(42);
   for (int t = 0; t < 300; t++) {
      int const n = 2 + gen() % 5;
      int const m = 2 + gen() % 3;
      std::vector<std::pair<int,int>> removed;   // (item, bin)
      for (int i = 0; i < n; i++)
         for (int v = 0; v < m; v++)
            if (gen() % 4 == 0)
               removed.push_back({i,v});
      Doms d(n);
      for (int i = 0; i < n; i++)
         for (int v = 0; v < m; v++)
            if (std::find(removed.begin(),removed.end(),std::make_pair(i,v)) == removed.end())
               d[i].push_back(v);
      int const expected = countByEnumeration(d);

      CPSolver::Ptr cp = Factory::makeSolver();
      auto x = makeRows(cp,n,m);
      bool rootFailed = false;
      TRYFAIL
         cp->post(new (cp) LexChainBit(x));
         for (auto& [i,v] : removed)
            cp->post(x[i] != v);
      ONFAIL
         rootFailed = true;
      ENDFAIL
      int found = 0;
      if (!rootFailed) {
         DFSearch search(cp,firstFail(cp,x));
         search.onSolution([&]() {
            std::vector<int> bins;
            for (auto& xi : x)
               bins.push_back(xi->min());
            assert(isRestrictedGrowth(bins));
         });
         found = search.solve().numberOfSolutions();
      }
      if (found != expected) {
         std::cerr << "instance " << t << ": " << found << " solutions, expected " << expected << std::endl;
         assert(false);
      }
      cp.dealloc();
   }
}

// The constraint wakes up on bound changes only. That suffices: at fixpoint, the first item
// that can take bin c can take no later bin, so c is its largest value, and removing a smaller
// value changes no first item. Hence posting it before random removals (incremental) and after
// them (from scratch) must give the same domains.
static void testBoundEventsSuffice() {
   std::mt19937 gen(7);
   for (int t = 0; t < 300; t++) {
      int const n = 3 + gen() % 5;
      int const m = 3 + gen() % 3;
      std::vector<std::pair<int,int>> removed;
      for (int i = 1; i < n; i++)
         for (int v = 0; v < m; v++)
            if (gen() % 3 == 0)
               removed.push_back({i,v});

      CPSolver::Ptr cpA = Factory::makeSolver();   // incremental: post, then remove
      auto xa = makeRows(cpA,n,m);
      bool failedA = false;
      TRYFAIL
         cpA->post(new (cpA) LexChainBit(xa));
         for (auto& [i,v] : removed)
            cpA->post(xa[i] != v);
      ONFAIL
         failedA = true;
      ENDFAIL

      CPSolver::Ptr cpB = Factory::makeSolver();   // from scratch: remove, then post
      auto xb = makeRows(cpB,n,m);
      bool failedB = false;
      auto c = new (cpB) LexChainBit(xb);         // built first: it reads the full domain size
      TRYFAIL
         for (auto& [i,v] : removed)
            cpB->post(xb[i] != v);
         cpB->post(c);
      ONFAIL
         failedB = true;
      ENDFAIL

      if (failedA != failedB || (!failedA && domsOf(xa,m) != domsOf(xb,m))) {
         std::cerr << "instance " << t << ": incremental and from-scratch propagation differ" << std::endl;
         assert(false);
      }
      cpA.dealloc();
      cpB.dealloc();
   }
}

int main() {
   testRoot();
   testEmptyBin();
   testBinNeedsEarlierItem();
   testEnumerate();
   testRandomCounts();
   testBoundEventsSuffice();
   std::cout << "testLexChainBit: all passed" << std::endl;
   return 0;
}
