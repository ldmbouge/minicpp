// Bin-packing tests. The first is Objective-CP's Clo/testPacking/main.m: five
// items of sizes 1, 2, 5, 9, 9 in two bins whose loads lie in 12..27. Every
// test compares the full set of solutions with brute-force enumeration:
//  - fixed cases with one load window for all bins;
//  - regressions: a last bin no item can go into whose window excludes 0 (it
//    was skipped and wrong solutions accepted), and item domains reaching past
//    the last bin (cut off at post);
//  - seeded random instances with per-item domains and per-bin windows, tight
//    enough to exercise the knapsack (NoSum) reasoning.
// Checks must run in Release builds too (CMake's Release adds -DNDEBUG).
#undef NDEBUG
#include <iostream>
#include <cassert>
#include <set>
#include <vector>
#include "core/solver.hpp"
#include "core/intvar.hpp"
#include "core/constraint.hpp"
#include "search/search.hpp"

using Sol = std::vector<int>;   // bin of each item, then the load of each bin

struct Instance {
   std::vector<int> w;                 // item sizes
   std::vector<std::vector<int>> dom;  // allowed bins of each item (may include bins >= nbBins)
   std::vector<int> lo, hi;            // load window of each bin
};

std::set<Sol> solveAll(const Instance& in) {
   using namespace Factory;
   CPSolver::Ptr cp = makeSolver();
   const int n = (int)in.w.size(), nb = (int)in.lo.size();
   std::vector<var<int>::Ptr> bin, load;
   for (int i = 0; i < n; i++) bin.push_back(makeIntVar(cp, in.dom[i]));
   for (int b = 0; b < nb; b++) load.push_back(makeIntVar(cp, in.lo[b], in.hi[b]));
   std::set<Sol> sols;
   TRYFAIL
      cp->post(binPacking(load, bin, in.w));
   ONFAIL
      cp.dealloc();
      return sols;
   ENDFAIL
   std::vector<var<int>::Ptr> all(bin.begin(), bin.end());
   all.insert(all.end(), load.begin(), load.end());
   DFSearch search(cp, firstFail(cp, all));
   search.onSolution([&] {
      Sol s;
      for (auto& v : all) s.push_back(v->min());
      sols.insert(s);
   });
   search.solve();
   cp.dealloc();
   return sols;
}

std::set<Sol> brute(const Instance& in) {
   std::set<Sol> sols;
   const int n = (int)in.w.size(), nb = (int)in.lo.size();
   Sol s(n);
   std::vector<int> load(nb, 0);
   auto rec = [&](auto&& self, int i) -> void {
      if (i == n) {
         for (int b = 0; b < nb; b++)
            if (load[b] < in.lo[b] || load[b] > in.hi[b]) return;
         Sol full = s;
         full.insert(full.end(), load.begin(), load.end());
         sols.insert(full);
         return;
      }
      for (int b : in.dom[i]) {
         if (b < 0 || b >= nb) continue;   // no such bin
         s[i] = b;
         load[b] += in.w[i];
         self(self, i + 1);
         load[b] -= in.w[i];
      }
   };
   rec(rec, 0);
   return sols;
}

Instance uniform(const std::vector<int>& w, int nb, int lmin, int lmax) {
   Instance in{w, {}, std::vector<int>(nb, lmin), std::vector<int>(nb, lmax)};
   std::vector<int> all;
   for (int b = 0; b < nb; b++) all.push_back(b);
   in.dom.assign(w.size(), all);
   return in;
}

void check(const Instance& in, const char* what) {
   auto got = solveAll(in), exp = brute(in);
   if (got != exp) {
      std::cout << what << ": " << got.size() << " solutions, expected " << exp.size() << std::endl;
      assert(false);
   }
}

int main() {
   // Fixed cases, one window for every bin.
   struct Case { std::vector<int> w; int bins, lmin, lmax; };
   const std::vector<Case> cases = {
      {{1, 2, 5, 9, 9}, 2, 12, 27},     // objcp's testPacking
      {{1, 2, 5, 9, 9}, 2, 13, 13},     // equal halves: no subset sums to 13, infeasible
      {{1, 2, 5, 9, 9}, 3, 0, 9},       // tight capacity
      {{4, 4, 3, 3, 2, 2, 1}, 3, 6, 7}, // loads fixed to 6 or 7
      {{0, 3, 0, 5, 2}, 2, 0, 6},       // zero-size items
      {{7, 7, 7}, 2, 0, 13},            // infeasible
   };
   for (auto& c : cases) {
      auto in = uniform(c.w, c.bins, c.lmin, c.lmax);
      check(in, "fixed case");
      std::cout << "packing: " << brute(in).size() << " solutions OK" << std::endl;
   }

   // Regression: no item domain contains bin 2, whose load must be 1 or 2. Infeasible;
   // the last bin used to be ignored, and solutions with load 1 or 2 reported for it.
   check(Instance{{3, 2, 5}, {{0, 1}, {0, 1}, {1}}, {0, 0, 1}, {10, 10, 2}}, "unreachable last bin");
   // Regression: bin 3 can take items at first, but propagation removes it from every
   // domain, and its load must be 1 or 2. Infeasible.
   check(Instance{{3, 2, 5, 2, 6}, {{1, 2, 3}, {1, 2}, {1}, {0, 1}, {0, 1}},
                  {7, 6, 3, 1}, {16, 10, 8, 2}}, "emptied last bin");
   // Regression: same, with the last bin's items all forced elsewhere by the windows.
   check(Instance{{3, 2, 3, 1}, {{0}, {0, 1, 2}, {0, 2}, {1, 2}}, {4, 3, 0}, {12, 10, 0}},
         "last bin closed by its window");
   // Item domains reaching past the last bin: those values are not bins.
   check(Instance{{2, 3, 4}, {{0, 1, 2, 5}, {1, 3}, {0, 4}}, {0, 0}, {9, 9}}, "bins past the last");
   std::cout << "packing regressions OK" << std::endl;

   // Seeded random instances.
   unsigned seed = 2026;
   auto rnd = [&seed](int k) { seed = seed * 1103515245u + 12345u; return (int)((seed >> 16) % (unsigned)k); };
   int nbSols = 0;
   for (int t = 0; t < 400; t++) {
      const int n = 3 + rnd(5), nb = 2 + rnd(3);
      Instance in;
      for (int i = 0; i < n; i++) in.w.push_back(1 + rnd(7));
      for (int b = 0; b < nb; b++) {
         in.lo.push_back(rnd(9));
         in.hi.push_back(in.lo.back() + rnd(8));
      }
      for (int i = 0; i < n; i++) {
         std::vector<int> d;
         for (int b = 0; b < nb; b++)
            if (rnd(4)) d.push_back(b);
         if (d.empty()) d.push_back(rnd(nb));
         in.dom.push_back(d);
      }
      check(in, "random instance");
      nbSols += (int)brute(in).size();
   }
   std::cout << "packing: 400 random instances OK (" << nbSols << " solutions)" << std::endl;
   return 0;
}
